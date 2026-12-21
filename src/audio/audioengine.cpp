#include "audioengine.h"

#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

#include "audio/midiinput.h"
#include "audio/midiroutes.h"
#include "miniaudio.h"

#ifdef __linux__
#include <dlfcn.h>

namespace {

// Install a no-op error handler into libasound to suppress the wall of
// "cannot find card '0'" messages ALSA prints on WSL and other systems
// without hardware audio. Uses dlopen so we don't link libasound explicitly.
void alsaErrorNoop(const char *, int, const char *, int, const char *, ...) {}

void suppressAlsaErrors()
{
    void *lib = dlopen("libasound.so.2", RTLD_LAZY);
    if (!lib)
        return;
    typedef void (*ErrFn)(const char *, int, const char *, int, const char *, ...);
    typedef void (*SetFn)(ErrFn);
    SetFn setfn;
    *reinterpret_cast<void **>(&setfn) = dlsym(lib, "snd_lib_error_set_handler");
    if (setfn)
        setfn(alsaErrorNoop);
    // Leave the handle open so the handler stays installed when miniaudio
    // later opens libasound itself (same shared library instance).
}

bool runningUnderWsl()
{
    QFile osrelease(QStringLiteral("/proc/sys/kernel/osrelease"));
    if (!osrelease.open(QIODevice::ReadOnly))
        return false;
    return osrelease.readAll().toLower().contains("microsoft");
}

} // namespace
#endif

AudioEngine::AudioEngine()
{
    // The default routes until the owner publishes the user's.
    m_liveRoutes.store(MidiRoutes().packed());
    syncLiveRoutes();
}

AudioEngine::~AudioEngine()
{
    shutdown();
}

bool AudioEngine::init(QString *error)
{
#ifdef __linux__
    suppressAlsaErrors();
    // Try PulseAudio before ALSA so WSLg's PulseAudio server is found
    // without probing (nonexistent) ALSA hardware.
    ma_backend linuxBackends[] = {ma_backend_pulseaudio, ma_backend_alsa};
    m_context = new ma_context;
    m_hasContext = (ma_context_init(linuxBackends, 2, nullptr, m_context) == MA_SUCCESS);
    if (!m_hasContext) {
        delete m_context;
        m_context = nullptr;
    }
#endif

    bool opened = openDevice(m_deviceConfig, 0, &m_deviceWarning);
    // A saved config this device can't open (a buffer size it rejects)
    // mustn't cost the user their audio: fall back to the defaults.
    if (!opened && m_deviceConfig != AudioDeviceConfig()) {
        opened = openDevice(AudioDeviceConfig(), 0, &m_deviceWarning);
        if (opened) {
            m_deviceConfig = AudioDeviceConfig();
            m_deviceWarning = QStringLiteral("The audio device could not be opened with the "
                                             "saved output settings, so the defaults are used.");
        }
    }
    if (!opened) {
        if (error)
            *error = QStringLiteral("Failed to initialize the audio output device.");
        return false;
    }
    m_sampleRate = double(m_device->sampleRate);
    m_click.setSampleRate(m_sampleRate);
    m_clickDelayLen = uint32_t(engineLatencySamples());
    m_clickDelay = std::make_unique<float[]>(size_t(std::max<uint32_t>(m_clickDelayLen, 1)) * 2);
    std::fill(m_clickDelay.get(),
              m_clickDelay.get() + size_t(std::max<uint32_t>(m_clickDelayLen, 1)) * 2, 0.0f);
    m_clickDelayPos = 0;
    m_clickScratch = std::make_unique<float[]>(size_t(kClickScratchFrames) * 2);

    m_bufCapacity = 8192;
    m_bufL = std::make_unique<float[]>(m_bufCapacity);
    m_bufR = std::make_unique<float[]>(m_bufCapacity);
    m_pvL = std::make_unique<float[]>(m_bufCapacity);
    m_pvR = std::make_unique<float[]>(m_bufCapacity);
    m_lvL = std::make_unique<float[]>(m_bufCapacity);
    m_lvR = std::make_unique<float[]>(m_bufCapacity);

    m_engine = std::make_unique<M4AEngine>();
    m4a_engine_init(m_engine.get(), float(m_sampleRate));
    m_previewEngine = std::make_unique<M4AEngine>();
    m4a_engine_init(m_previewEngine.get(), float(m_sampleRate));
    m_liveEngine = std::make_unique<M4AEngine>();
    m4a_engine_init(m_liveEngine.get(), float(m_sampleRate));
    m4a_engine_set_live_mode(m_liveEngine.get(), true);
    m_player.setMirror(m_liveEngine.get());
    // The song engine's CPU estimate hears the song's structure (D5: the
    // live and preview engines publish nothing).
    m_player.setCostHooks(true);

    if (ma_device_start(m_device) != MA_SUCCESS) {
        if (error)
            *error = QStringLiteral("Failed to start the audio output device.");
        ma_device_uninit(m_device);
        delete m_device;
        m_device = nullptr;
        return false;
    }
    m_deviceStarted = true;
    return true;
}

void AudioEngine::shutdown()
{
    if (m_device) {
        ma_device_uninit(m_device); // stops the audio thread
        delete m_device;
        m_device = nullptr;
        m_deviceStarted = false;
    }
    drainPendingTimeline(false);
    if (m_wasapiContext) {
        ma_context_uninit(m_wasapiContext);
        delete m_wasapiContext;
        m_wasapiContext = nullptr;
    }
    if (m_engine) {
        m4a_engine_destroy(m_engine.get());
        m_engine.reset();
    }
    if (m_previewEngine) {
        m4a_engine_destroy(m_previewEngine.get());
        m_previewEngine.reset();
    }
    m_player.setMirror(nullptr);
    if (m_liveEngine) {
        m4a_engine_destroy(m_liveEngine.get());
        m_liveEngine.reset();
    }
    m_audition.reset();
    m_timeline = nullptr;
    m_uiTimeline = nullptr;
    m_voicegroup = nullptr;
    if (m_context) {
        if (m_hasContext)
            ma_context_uninit(m_context);
        delete m_context;
        m_context = nullptr;
        m_hasContext = false;
    }
}

bool AudioEngine::openDevice(const AudioDeviceConfig &config, uint32_t sampleRate, QString *warning)
{
    if (warning)
        warning->clear();
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    // 0 is the device's native rate. A reopen asks for the rate the engines
    // already run at; miniaudio resamples if the new stream's differs (an
    // exclusive stream always runs at the device's own format).
    cfg.sampleRate = sampleRate;
    cfg.dataCallback = &AudioEngine::dataCallback;
    cfg.pUserData = this;
    // Buffering: PORYDAW_AUDIO_PERIOD_MS overrides when set, then the
    // user's setting. Under WSL the default is 30 ms periods — WSLg's
    // PulseAudio rides the RDP transport, which underruns at miniaudio's
    // 10 ms low-latency default and is heard as constant crackling.
    bool havePeriodMs = false;
    int periodMs = qEnvironmentVariableIntValue("PORYDAW_AUDIO_PERIOD_MS", &havePeriodMs);
    if (!havePeriodMs || periodMs <= 0) {
        periodMs = config.periodMs;
        havePeriodMs = periodMs > 0;
    }
#ifdef __linux__
    if ((!havePeriodMs || periodMs <= 0) && runningUnderWsl()) {
        periodMs = 30;
        havePeriodMs = true;
    }
#endif
    if (havePeriodMs && periodMs > 0)
        cfg.periodSizeInMilliseconds = uint32_t(std::clamp(periodMs, 1, 500));

    ma_context *context = m_hasContext ? m_context : nullptr;
    m_device = new ma_device;
    ma_result result = MA_ERROR;
#ifdef _WIN32
    if (config.exclusive) {
        // Exclusive mode is WASAPI's alone. Without a context miniaudio
        // walks every backend, and DirectSound (or the silent Null device)
        // would quietly accept an exclusive request WASAPI refused.
        if (!m_wasapiContext) {
            const ma_backend wasapi[] = {ma_backend_wasapi};
            m_wasapiContext = new ma_context;
            if (ma_context_init(wasapi, 1, nullptr, m_wasapiContext) != MA_SUCCESS) {
                delete m_wasapiContext;
                m_wasapiContext = nullptr;
            }
        }
        const ma_device_config shared = cfg;
        cfg.playback.shareMode = ma_share_mode_exclusive;
        // Exclusive mode is asked for to get low latency, so its Default is
        // small periods rather than miniaudio's 10 ms.
        if (cfg.periodSizeInMilliseconds == 0)
            cfg.periodSizeInMilliseconds = AudioDeviceConfig::kExclusiveDefaultPeriodMs;
        // One period: miniaudio hands WASAPI period × periods as the
        // exclusive stream's periodicity, so the default 3 would triple it.
        cfg.periods = 1;
        result = m_wasapiContext ? ma_device_init(m_wasapiContext, &cfg, m_device)
                                 : MA_BACKEND_NOT_ENABLED;
        cfg = shared; // the fallback keeps the backend's own buffering
        if (result != MA_SUCCESS) {
            // miniaudio never falls back by itself: retry shared, and say why.
            if (warning) {
                *warning = result == MA_BUSY
                               ? QStringLiteral("Exclusive mode is unavailable: another app is "
                                                "using the audio device. Using shared mode.")
                               : QStringLiteral("The audio device refused exclusive mode (%1). "
                                                "Using shared mode.")
                                     .arg(QString::fromUtf8(ma_result_description(result)));
            }
        }
    }
#endif
    if (result != MA_SUCCESS)
        result = ma_device_init(context, &cfg, m_device);
    if (result != MA_SUCCESS) {
        delete m_device;
        m_device = nullptr;
        return false;
    }
    // When every real backend fails (headless CI, WSL without libpulse),
    // miniaudio's default context falls back to its null device: playback
    // runs but is silent. Record which backend won so the UI can warn.
    m_backendName = QString::fromUtf8(ma_get_backend_name(m_device->pContext->backend));
    m_isNullBackend = (m_device->pContext->backend == ma_backend_null);
    // The internal period counts frames at the stream's own rate, which an
    // exclusive stream (the device's format) may not share with the engines.
    const uint32_t internalRate = m_device->playback.internalSampleRate;
    const uint32_t clientRate = m_device->sampleRate;
    m_periodFrames =
        int(internalRate > 0 ? uint64_t(m_device->playback.internalPeriodSizeInFrames) *
                                   clientRate / internalRate
                             : m_device->playback.internalPeriodSizeInFrames);
    m_periodCount = int(m_device->playback.internalPeriods);
    m_exclusive = m_device->playback.shareMode == ma_share_mode_exclusive;
    // An event-driven exclusive stream double-buffers: the device plays one
    // period while the next is rendered, so two periods are in flight.
    if (m_exclusive)
        m_periodCount = std::max(m_periodCount, 2);
    return true;
}

bool AudioEngine::reopenDevice(const AudioDeviceConfig &config, QString *error)
{
    // Never initialized (or init failed): the next init picks config up.
    if (!m_engine) {
        m_deviceConfig = config;
        return false;
    }
    const AudioDeviceConfig previous = m_deviceConfig;
    if (m_device) {
        ma_device_uninit(m_device); // stops the audio thread
        delete m_device;
        m_device = nullptr;
    }
    m_deviceStarted = false;
    drainPendingTimeline(true); // the new thread starts on the current timeline
    const uint32_t rate = uint32_t(std::lround(m_sampleRate));
    bool opened = openDevice(config, rate, &m_deviceWarning);
    if (opened) {
        m_deviceConfig = config;
    } else {
        opened = openDevice(previous, rate, &m_deviceWarning);
        if (error)
            *error = opened ? QStringLiteral("The audio device could not be opened with these "
                                             "settings, so the previous ones are kept.")
                            : QStringLiteral("The audio output device could not be reopened.");
        if (!opened) {
            // Nothing describes a device that isn't there.
            m_backendName.clear();
            m_periodFrames = 0;
            m_periodCount = 0;
            m_exclusive = false;
            m_deviceWarning.clear();
            return false;
        }
    }
    // A harness that parked the device keeps it parked.
    if (!m_deviceHeldForTest)
        m_deviceStarted = ma_device_start(m_device) == MA_SUCCESS;
    return m_deviceStarted || m_deviceHeldForTest;
}

void AudioEngine::loadSong(const MidiTimeline *timeline, LoadedVoiceGroup *voicegroup,
                           const SongSettings &settings)
{
    // Cold swap: the audio thread must not be running while pointers change.
    if (m_deviceStarted)
        ma_device_stop(m_device);
    drainPendingTimeline(false); // superseded: the song it belonged to goes
    m_pendingSeek.store(kNoPendingSeek, std::memory_order_release);

    m_timeline = timeline;
    m_uiTimeline = timeline;
    m_voicegroup = voicegroup;
    m_settings = settings;

    // Fresh engine state for the new song (safe here: device is stopped, and
    // init/set_pcm_freq_mode reprogram the PCM ring).
    m4a_engine_destroy(m_engine.get());
    m4a_engine_init(m_engine.get(), float(m_sampleRate));
    m4a_engine_set_voicegroup(m_engine.get(), m_voicegroup ? m_voicegroup->voices : nullptr);
    applySongSettings(m_engine.get(), m_settings);
    // Latch the song's initial controller state and prime each track's voice
    // so auditioned notes (previewNote) sound as they would in the song
    // before playback has ever dispatched the track's events. Playback
    // re-dispatches the real events, so this changes nothing it plays.
    if (m_timeline) {
        TimelinePlayer::chase(m_engine.get(), m_timeline, 0);
        TimelinePlayer::primeVoices(m_engine.get(), m_timeline, 0);
    }
    resetPreviewEngine();
    resetLiveEngine(0);
    clearTimedPreviews();
    // The fresh engine holds nothing the keyboard moved.
    m_liveTouched = TouchedLanes();
    dropLiveLatch();
    m_liveFollow = LiveFollow();
    dropPunchMask();

    // No transition will run cutAllSound for this stop: cut the click too.
    cutClicks();
    m_clickQueueCount = 0;
    m_transport.store(static_cast<int>(Transport::Stopped));
    m_appliedTransport = static_cast<int>(Transport::Stopped);
    markTransportApplied(); // no callback runs: nothing is pending
    resetCountIn();
    m_captureBegun = 0;
    m_heldEnd = 0;
    m_muteMask.store(0);
    m_soloMask.store(0);
    m_appliedMute = 0;
    m_player.reset();
    m_costStart = CostStart::None;
    clearCpuCost();
    m_playhead.store(0);
    m_activePcm.store(0);
    m_activeCgb.store(0);
    m_activeLivePcm.store(0);

    if (m_deviceStarted)
        ma_device_start(m_device);
}

void AudioEngine::updateTimeline(const MidiTimeline *timeline,
                                 std::unique_ptr<MidiTimeline> retired)
{
    if (!m_uiTimeline || !timeline)
        return; // `retired` goes with the return
    reapRetiredTimelines();
    m_uiTimeline = timeline;

    // The cold route: a take's track move waiting for this rebuild moves the
    // live target and the latch with the new timeline's indices, which must
    // be in step with the UI (setLiveTarget keeps the old index until then),
    // so it stays synchronous. A device that isn't running has no callback
    // to apply a swap; a full ring means the callback hasn't caught up with
    // the last kSwapRing edits.
    const bool ringFull = m_swapHead.load(std::memory_order_relaxed) -
                              m_swapApplied.load(std::memory_order_acquire) >=
                          kSwapRing;
    if (!m_deviceStarted || m_liveFollow.generation || ringFull) {
        m_coldSwaps++;
        if (m_deviceStarted)
            ma_device_stop(m_device);
        drainPendingTimeline(true); // on the device's thread no more
        // A seek published but not yet applied by the audio thread must
        // survive the rebuild — dropping it would silently ignore an
        // edit-cursor move that raced this edit. The device is stopped, so
        // the exchange can't race applyPendingSeek.
        const uint64_t pending = m_pendingSeek.exchange(kNoPendingSeek, std::memory_order_acq_rel);
        const uint64_t pos = pending != kNoPendingSeek ? pending : m_player.position();
        // A seek raced in: the pass ends there, and the latch with it (the
        // full chase below covers its lanes).
        if (pos != m_player.position()) {
            captureBoundary(m_player.position(), pos);
            dropLiveLatch();
        }
        // The take's track moved (followLiveTrack): the sound and the latch
        // move with it, here, with the timeline that has the track at its new
        // index. The full chase below hands the old index to whichever track
        // has it now, and the reapply re-sends the knobs' values on the new
        // one.
        if (m_liveFollow.generation) {
            const LiveFollow follow = std::exchange(m_liveFollow, LiveFollow());
            if (capturing() && follow.generation == m_captureBegun && m_liveTrack == follow.from) {
                m_liveTrack = follow.to;
                if (m_liveTarget.load() == follow.from)
                    m_liveTarget.store(follow.to);
                if (m_liveLatch.track == follow.from)
                    m_liveLatch.track = follow.to;
            }
            // The punch mask silences the take's track wherever it now is.
            if (capturing() && follow.generation == m_captureBegun &&
                m_punchMaskGen == follow.generation && m_punchMask.track == follow.from)
                m_punchMask.track = follow.to;
        }
        swapTimeline(timeline, pos);
        if (m_deviceStarted)
            ma_device_start(m_device);
        return; // `retired` goes with the return: nothing reads it any more
    }

    // The hot route: published for the callback (applyPendingTimeline). The
    // old timeline stays the callback's until then.
    const uint32_t generation = m_swapHead.load(std::memory_order_relaxed) + 1;
    m_swapSlot[generation % kSwapRing].store(timeline, std::memory_order_relaxed);
    m_swapHead.store(generation, std::memory_order_release);
    if (retired)
        m_retiredTimelines.push_back({generation, std::move(retired)});
}

// The swap itself, on whichever thread owns the engine state at the time:
// the callback (applyPendingTimeline) or the UI thread with the device
// stopped (updateTimeline's cold route, drainPendingTimeline).
void AudioEngine::swapTimeline(const MidiTimeline *timeline, uint64_t pos)
{
    m_timeline = timeline;
    // A take still recording keeps its mask, on the new timeline's samples
    // (the edit may have moved the tempo); so does an ended one whose commit
    // hasn't landed (an edit group held open: other edits rebuild first).
    // The commit's own rebuild (endPunchMaskAtRebuild), or one after the UI
    // let it go, plays the song as it now is.
    if (m_punchMaskGen && !capturing()) {
        // Through the seqlock: the UI may be mid-write (a new take's
        // setPunchMask). A torn read keeps the mask; applyPunchMask, right
        // after in the same callback, settles it.
        PunchRequest r;
        const bool kept = !readPunchRequest(&r) || (r.generation == m_punchMaskGen && !r.ending);
        if (!kept)
            dropPunchMask();
    }
    placePunchMask();
    m_player.seek(pos, m_timeline);
    m_playhead.store(pos);
    // Release sounding notes: their note-offs may have moved or vanished in
    // the rebuilt timeline. Envelopes fade naturally, so brief edits during
    // playback don't hard-cut the audio. The live engine's too: the table
    // and held keys clearTimedPreviews forgets would never get a note-off.
    for (int track = 0; track < MAX_TRACKS; track++) {
        m4a_engine_all_notes_off(m_engine.get(), track);
        m4a_engine_all_notes_off(m_liveEngine.get(), track);
    }
    clearTimedPreviews();
    // Re-latch controller state from the rebuilt timeline: the edit may have
    // deleted or moved the events behind the engine's current bend/CC values
    // (e.g. clearing a lane), which would otherwise stay latched until stop.
    TimelinePlayer::chase(m_engine.get(), m_timeline, pos);
    TimelinePlayer::primeVoices(m_engine.get(), m_timeline, pos);
    syncLiveEngine(pos);
    // Except on the lanes a take holds: what you hear there stays what the
    // take commits, edit or no edit.
    reapplyLiveLatch();
}

// Callback: the latest published timeline, if any, at the player's current
// position. Runs after the transport transition (a Stop's rewind is where
// the swap lands) and before the pending seek (which then lands on the new
// timeline, so an edit never drops a seek that raced it).
void AudioEngine::applyPendingTimeline()
{
    const uint32_t head = m_swapHead.load(std::memory_order_acquire);
    if (head == m_swapApplied.load(std::memory_order_relaxed))
        return;
    const MidiTimeline *timeline = m_swapSlot[head % kSwapRing].load(std::memory_order_relaxed);
    if (timeline && m_timeline)
        swapTimeline(timeline, m_player.position());
    // After the swap: the old timeline is no longer read here, so the UI may
    // free it.
    m_swapApplied.store(head, std::memory_order_release);
}

// UI thread, device stopped (or never started): settles a swap the callback
// hasn't applied, then frees the timelines it has let go.
void AudioEngine::drainPendingTimeline(bool apply)
{
    const uint32_t head = m_swapHead.load(std::memory_order_relaxed);
    if (head != m_swapApplied.load(std::memory_order_acquire)) {
        const MidiTimeline *timeline = m_swapSlot[head % kSwapRing].load(std::memory_order_relaxed);
        if (apply && timeline && m_timeline)
            swapTimeline(timeline, m_player.position());
        m_swapApplied.store(head, std::memory_order_release);
    }
    reapRetiredTimelines();
}

void AudioEngine::reapRetiredTimelines()
{
    const uint32_t applied = m_swapApplied.load(std::memory_order_acquire);
    m_retiredTimelines.erase(std::remove_if(m_retiredTimelines.begin(), m_retiredTimelines.end(),
                                            [applied](const RetiredTimeline &r) {
                                                return int32_t(applied - r.generation) >= 0;
                                            }),
                             m_retiredTimelines.end());
}

void AudioEngine::seek(uint64_t samplePos)
{
    if (!m_uiTimeline)
        return;
    m_pendingSeek.store(samplePos, std::memory_order_release);
}

void AudioEngine::applyPendingSeek()
{
    const uint64_t samplePos = m_pendingSeek.load(std::memory_order_acquire);
    if (samplePos == kNoPendingSeek)
        return;
    // A Stop or Pause stored after this callback applied the transport, and
    // before this seek (stopPlayback's return to the edit cursor): applied
    // here, under the Playing this callback still renders, a Stop's rewind
    // next callback would land on top of it, and a Pause would hold a block
    // past it. Left for the next callback, which applies the transport
    // first. (The acquire above makes that store visible to this load.)
    const int requested = m_transport.load();
    if (requested != m_appliedTransport && requested != static_cast<int>(Transport::Playing))
        return;
    // The playhead moves before the seek is cleared, so
    // targetPlayheadSamples() never sees the pre-seek position in between
    // (the display flashing back). A newer seek arriving meanwhile stays
    // pending for the next callback.
    if (m_timeline)
        m_playhead.store(samplePos);
    uint64_t expected = samplePos;
    m_pendingSeek.compare_exchange_strong(expected, kNoPendingSeek, std::memory_order_acq_rel);
    if (!m_timeline)
        return;

    for (int track = 0; track < MAX_TRACKS; track++) {
        m4a_engine_all_notes_off(m_engine.get(), track);
        m4a_engine_all_notes_off(m_liveEngine.get(), track); // as updateTimeline
    }
    const uint64_t from = m_player.position();
    clearTimedPreviews();
    cutClicks();
    m_player.seek(samplePos, m_timeline);
    captureBoundary(from, samplePos);
    // A seek while playing continues the song there for the CPU estimate.
    if (m_appliedTransport == static_cast<int>(Transport::Playing))
        requestCostContinue();
    // A seek inside a punch take is another pass of it, still masked; once
    // the take has ended it's ordinary playback.
    if (!capturing())
        dropPunchMask();
    m_heldEnd = 0;   // playback moved off where the take ended
    dropLiveLatch(); // the pass ends; the full chase covers its lanes
    TimelinePlayer::chase(m_engine.get(), m_timeline, samplePos);
    TimelinePlayer::primeVoices(m_engine.get(), m_timeline, samplePos);
    syncLiveEngine(samplePos);
}

void AudioEngine::updateSettings(const SongSettings &settings)
{
    if (m_deviceStarted)
        ma_device_stop(m_device);
    drainPendingTimeline(true);
    m_settings = settings;
    // The mixer and rate setters are no-ops when unchanged, so a mid-song
    // volume or polyphony edit never restarts the PCM ring.
    applySongSettings(m_engine.get(), m_settings);
    resetPreviewEngine();
    // The live engine takes the settings in place (unchanged setters are
    // no-ops): a reinit would cut the keyboard's held notes and drop the
    // lanes it moved, which the main engine keeps here.
    applyLiveEngineSettings();
    if (m_deviceStarted)
        ma_device_start(m_device);
}

// The live engine's copy of the song settings. Its mixer is always the
// vanilla one (live mode has no HQ path), but its rate follows the rate the
// main engine actually plays: under the HQ mixer 7884 Hz snaps to 13379.
void AudioEngine::applyLiveEngineSettings()
{
    applySongSettings(m_liveEngine.get(), m_settings);
    m4a_engine_set_pcm_freq_mode(m_liveEngine.get(), m_engine->pcmFreqMode);
}

void AudioEngine::updateVoicegroup(LoadedVoiceGroup *voicegroup)
{
    if (m_deviceStarted)
        ma_device_stop(m_device);
    drainPendingTimeline(true); // the chase below reads the current timeline
    m4a_engine_all_sound_off(m_engine.get());
    clearTimedPreviews();
    m_voicegroup = voicegroup;
    m4a_engine_set_voicegroup(m_engine.get(), m_voicegroup ? m_voicegroup->voices : nullptr);
    // Re-latch program changes: the tracks' instrument state still points
    // into the old voices array until the chase reapplies it.
    if (m_timeline) {
        TimelinePlayer::chase(m_engine.get(), m_timeline, m_playhead.load());
        TimelinePlayer::primeVoices(m_engine.get(), m_timeline, m_playhead.load());
        reapplyLiveLatch(); // as updateTimeline
    }
    resetPreviewEngine();
    resetLiveEngine(m_playhead.load());
    // The engine forgot the song with its old voices (its CPU estimate
    // resets on a new voicegroup): a playing song is declared again where
    // it stands.
    if (m_appliedTransport == static_cast<int>(Transport::Playing))
        requestCostContinue();
    if (m_deviceStarted)
        ma_device_start(m_device);
}

ToneData *AudioEngine::previewVoices() const
{
    return m_voicegroup ? m_voicegroup->voices : nullptr;
}

// Rebuilds the audition instance to match the main engine's settings and
// voicegroup. Cold: callers have stopped the device.
void AudioEngine::resetPreviewEngine()
{
    if (!m_previewEngine)
        return;
    m4a_engine_destroy(m_previewEngine.get());
    m4a_engine_init(m_previewEngine.get(), float(m_sampleRate));
    m4a_engine_set_voicegroup(m_previewEngine.get(), previewVoices());
    applySongSettings(m_previewEngine.get(), m_settings);
    m_previewVoiceKey = -1;
    // The reinit destroyed every channel, so all audition slots retire.
    m_audition.reset();
}

// Rebuilds the live instance: live mode, the song's voicegroup and settings
// (the HQ mixer is vanilla there: live mode has no HQ path), then the
// song's track state at `pos`. Cold: callers have stopped the device.
void AudioEngine::resetLiveEngine(uint64_t pos)
{
    if (!m_liveEngine)
        return;
    m4a_engine_destroy(m_liveEngine.get());
    m4a_engine_init(m_liveEngine.get(), float(m_sampleRate));
    m4a_engine_set_live_mode(m_liveEngine.get(), true);
    m4a_engine_set_voicegroup(m_liveEngine.get(), previewVoices());
    applyLiveEngineSettings();
    // The reinit destroyed every channel: nothing timed or held survives.
    m_timedActiveCount = 0;
    m_previewTrack = -1;
    m_previewKey = -1;
    syncLiveEngine(pos);
}

// The live instance's tracks follow the song's state at `pos`, as the main
// engine's do (chase + primeVoices), plus the lanes the keyboard holds.
void AudioEngine::syncLiveEngine(uint64_t pos)
{
    if (!m_liveEngine || !m_timeline)
        return;
    TimelinePlayer::chase(m_liveEngine.get(), m_timeline, pos);
    TimelinePlayer::primeVoices(m_liveEngine.get(), m_timeline, pos);
    if (m_liveLatch.any() && capturing()) {
        const int track = m_liveLatch.track;
        const TouchedLanes &lanes = m_liveLatch.lanes;
        if (lanes.program)
            m4a_engine_program_change(m_liveEngine.get(), track, m_liveProgramValue);
        for (int cc = 0; cc < 128; cc++)
            if (lanes.hasCc(uint8_t(cc)))
                m4a_engine_cc(m_liveEngine.get(), track, uint8_t(cc), m_liveCcValue[cc]);
        if (lanes.bend)
            m4a_engine_pitch_bend(m_liveEngine.get(), track, m_liveBendValue);
    }
}

// The volume byte carried by a preview command: 0xFF means "leave the track's
// VOL alone", any other value is a VOL byte clamped into range.
static uint8_t previewVolumeByte(int rawVolume)
{
    if (rawVolume < 0)
        return 0xFF;
    return uint8_t(std::min(rawVolume, MAX_SONG_VOLUME));
}

// The pan byte carried by a preview command: 0xFF means "leave the track's
// PAN alone", any other value is the engine's pan biased into 0-127.
static uint8_t previewPanByte(int pan)
{
    if (pan < -64 || pan > 63)
        return 0xFF;
    return uint8_t(pan + 64);
}

void AudioEngine::previewNote(uint8_t track, uint8_t key, uint8_t velocity, int rawVolume, int pan)
{
    m_previewGen++;
    m_previewCmd.store((uint64_t(previewPanByte(pan)) << 40) | (uint64_t(m_previewGen) << 32) |
                       (uint64_t(previewVolumeByte(rawVolume)) << 24) |
                       (uint64_t(track & 0x0F) << 16) | (uint64_t(key & 0x7F) << 8) | velocity);
}

void AudioEngine::previewNoteTimed(uint8_t track, uint8_t key, uint8_t velocity,
                                   uint32_t durationSamples, int rawVolume, int pan)
{
    if (velocity > 0 && durationSamples == 0)
        return;
    const uint32_t w = m_timedWrite.load(std::memory_order_relaxed);
    if (w - m_timedRead.load(std::memory_order_acquire) >= kTimedRingSize)
        return;
    m_timedRing[w % kTimedRingSize] = {
        uint8_t(track & 0x0F),        uint8_t(key & 0x7F), velocity,
        previewVolumeByte(rawVolume), previewPanByte(pan), durationSamples};
    m_timedWrite.store(w + 1, std::memory_order_release);
}

void AudioEngine::previewVoice(uint8_t voice, uint8_t key, uint8_t velocity)
{
    m_previewVoiceGen++;
    m_previewVoiceCmd.store((uint64_t(m_previewVoiceGen) << 32) | (uint64_t(voice & 0x7F) << 16) |
                            (uint64_t(key & 0x7F) << 8) | velocity);
}

void AudioEngine::unloadSong()
{
    if (m_deviceStarted)
        ma_device_stop(m_device);
    // Hard-cut sounding channels while the device is parked. Both transport
    // fields are assigned below, so the callback's Playing→Stopped transition
    // never fires and cutAllSound would never run — leaving mid-note channels
    // CHN_ON (with no note-offs coming after the player reset) still reading
    // WaveData owned by the voicegroup the caller frees right after this
    // returns. loadSong is exempt only because its engine reinit zeroes the
    // channels.
    m4a_engine_all_sound_off(m_engine.get());
    drainPendingTimeline(false); // superseded: the song goes
    m_pendingSeek.store(kNoPendingSeek, std::memory_order_release);
    m_timeline = nullptr;
    m_uiTimeline = nullptr;
    m_voicegroup = nullptr;
    m4a_engine_set_voicegroup(m_engine.get(), nullptr);
    m_liveTouched = TouchedLanes(); // no song to hand anything back to
    dropLiveLatch();
    m_liveFollow = LiveFollow();
    dropPunchMask();
    resetPreviewEngine();
    resetLiveEngine(0);
    clearTimedPreviews();
    cutClicks(); // the skipped transition would have cut it too
    m_clickQueueCount = 0;
    m_transport.store(static_cast<int>(Transport::Stopped));
    m_appliedTransport = static_cast<int>(Transport::Stopped);
    markTransportApplied(); // no callback runs: nothing is pending
    resetCountIn();
    m_captureBegun = 0;
    m_heldEnd = 0;
    m_player.reset();
    // The transition that would have stopped the song is skipped too.
    m4a_engine_cost_song_stop(m_engine.get());
    m_costStart = CostStart::None;
    clearCpuCost();
    m_playhead.store(0);
    if (m_deviceStarted)
        ma_device_start(m_device);
}

// The cold paths' answer to transportPending: the device is stopped, so the
// transport they set is applied as they set it.
void AudioEngine::markTransportApplied()
{
    m_seenTransportSeq = m_transportSeq.load();
    m_appliedTransportSeq.store(m_seenTransportSeq, std::memory_order_release);
}

void AudioEngine::play()
{
    if (songLoaded()) {
        m_transport.store(static_cast<int>(Transport::Playing));
        m_transportSeq.fetch_add(1);
    }
}

void AudioEngine::playWithCountIn(uint64_t startSample, const ClickGrid::CountIn &countIn)
{
    if (!songLoaded() || transport() != Transport::Stopped)
        return;
    seek(startSample);
    if (countIn.lengthSamples > 0) {
        // The seqlock's write side (see m_countInState).
        uint64_t words[kCountInWords] = {};
        std::memcpy(words, &countIn, sizeof countIn);
        std::atomic_thread_fence(std::memory_order_release);
        for (size_t i = 0; i < kCountInWords; i++)
            m_countInRequest[i].store(words[i], std::memory_order_relaxed);
        m_countInGen += kCountInGenStep;
        m_countInState.store(m_countInGen | kCountInRequested, std::memory_order_release);
    }
    m_transport.store(static_cast<int>(Transport::Playing));
    m_transportSeq.fetch_add(1);
}

void AudioEngine::pause()
{
    if (transport() == Transport::Playing) {
        m_transport.store(static_cast<int>(Transport::Paused));
        m_transportSeq.fetch_add(1);
    }
    // After the transport: a callback that sees the count-in gone sees why.
    m_countInState.store(m_countInGen | kCountInIdle, std::memory_order_release);
}

void AudioEngine::stop()
{
    // Cancel before publishing the transport change: once the callback can
    // see Stopped, no stale seek may survive to move the rewound playhead.
    m_pendingSeek.store(kNoPendingSeek, std::memory_order_release);
    m_transport.store(static_cast<int>(Transport::Stopped));
    m_transportSeq.fetch_add(1);
    m_countInState.store(m_countInGen | kCountInIdle, std::memory_order_release);
}

uint64_t AudioEngine::polyLostTotal() const
{
    // The engine header documents these counters as safe for lock-free
    // monitor reads from the GUI thread.
    if (!m_engine)
        return 0;
    // Tail cuts are deliberately excluded: a shortened release is barely
    // audible, and folding it in makes the transport-bar count alarmingly
    // large. The Polyphony dock still shows tail cuts in their own column.
    uint64_t total = 0;
    for (int t = 0; t < MAX_TRACKS; t++) {
        total += m_engine->polyDropCount[t];
        total += m_engine->polyStealCount[t];
    }
    return total;
}

void AudioEngine::polySnapshot(PolySnapshot *out) const
{
    *out = PolySnapshot{};
    if (!m_engine)
        return;
    const M4AEngine *engine = m_engine.get();
    out->maxPcmChannels = engine->maxPcmChannels;
    out->invert = engine->polyDebugInvert;
    // Total first, then the ring: an event published after this line shows up
    // next poll instead of tearing this one's newest row.
    out->eventTotal = engine->polyEventTotal;
    for (int i = 0; i < M4A_POLY_EVENT_CAPACITY; i++)
        out->events[i] = engine->polyEvents[i];
    for (int t = 0; t < MAX_TRACKS; t++) {
        out->drop[t] = engine->polyDropCount[t];
        out->steal[t] = engine->polyStealCount[t];
        out->tailCut[t] = engine->polyTailCutCount[t];
    }
    for (int i = 0; i < TOTAL_PCM_CHANNELS; i++) {
        const M4APCMChannel &ch = engine->pcmChannels[i];
        out->pcm[i] = {(ch.status & CHN_ON) != 0, (ch.status & (CHN_STOP | CHN_IEC)) != 0,
                       uint8_t(ch.trackIndex), uint8_t(ch.midiKey)};
    }
    for (int i = 0; i < TOTAL_CGB_CHANNELS; i++) {
        const M4ACGBChannel &ch = engine->cgbChannels[i];
        out->cgb[i] = {(ch.status & CHN_ON) != 0, (ch.status & (CHN_STOP | CHN_IEC)) != 0,
                       uint8_t(ch.trackIndex), uint8_t(ch.midiKey)};
    }
}

void AudioEngine::dataCallback(ma_device *device, void *output, const void *, uint32_t frameCount)
{
    auto *self = static_cast<AudioEngine *>(device->pUserData);
    self->process(static_cast<float *>(output), frameCount);
}

uint32_t AudioEngine::effectiveMuteMask() const
{
    const uint32_t mute = m_muteMask.load();
    const uint32_t solo = m_soloMask.load();
    // Tracks beyond the music player's budget are silent in-game
    // (MPlayStart never starts them); solo cannot bring them back.
    return ((solo ? (mute | ~solo) : mute) | trackBudgetMuteMask(m_settings.trackBudget)) & 0xFFFF;
}

void AudioEngine::applyTransportTransition()
{
    // The sequence before the transport (see m_transportSeq): published at
    // the callback's end, it never claims a request this callback missed.
    m_seenTransportSeq = m_transportSeq.load();
    const int t = m_transport.load();
    if (t == m_appliedTransport)
        return;

    // Every transition cuts hard. Pause and Stop must fall silent — a
    // note-off alone leaves a slow-release voice ringing for seconds — and
    // entering Playing must halt auditions before the song sounds (while
    // stopped or paused a preview can ring or still be counting down).
    // Preview bookkeeping is
    // dropped with the sound (queued-but-unstarted previews too) so no
    // stale note-off can later cut a playback note on the same track and
    // key.
    cutAllSound();
    // Stop and Pause end the take, and its latch, where the player stopped.
    // For Pause this is also the catch-all's in applyMidiInput; Stop needs it
    // here, as it rewinds the player to 0 below, where the catch-all would
    // chase the lanes, while every other lane stays at the stop position.
    releaseLiveLatch(m_player.position());
    switch (static_cast<Transport>(t)) {
    case Transport::Stopped:
        cancelCountIn();
        m_player.reset();
        dropPunchMask(); // the take ended with it
        m_heldEnd = 0;
        m4a_engine_cost_song_stop(m_engine.get());
        m_costStart = CostStart::None;
        break;
    case Transport::Paused:
        cancelCountIn();
        dropPunchMask();
        m4a_engine_cost_song_stop(m_engine.get());
        m_costStart = CostStart::None;
        break;
    case Transport::Playing:
        // No player reset here: the Stopped transition already rewound to 0,
        // and a seek() between stop and play deliberately moves the start.
        // The song starts (from stop) or continues (from a pause) where the
        // player stands, once a count-in (if any) has run: the render
        // declares it.
        if (m_appliedTransport == static_cast<int>(Transport::Stopped)) {
            m4a_engine_reset_poly_stats(m_engine.get());
            // The CPU peak is per playback from stop (D8).
            m4a_engine_reset_frame_cost_max(m_engine.get());
            m_costStart = CostStart::Start;
        } else {
            requestCostContinue();
        }
        break;
    }
    m_appliedTransport = t;
}

// Audio thread: the count-in has run its length; the song starts where the
// player holds (the start it seeked to). The capture armed for it begins
// here, and every key sounding now (held, or under the pedal) is recorded
// from here as played (M6); keys released during the count-in are gone.
void AudioEngine::finishCountIn()
{
    cancelCountIn();
    // A start at or past the loop end (a seek during the count-in) wraps
    // now, before the take begins: settleLoopWrap held off while the song
    // was held, and the take's Begin and held keys belong at the loop start.
    m_player.settleWrap(m_engine.get(), m_timeline, m_loopEnabled.load(), m_appliedMute,
                        &m_liveLatch, &m_punchMask);
    syncCapture();
    if (!capturing())
        return;
    const uint32_t late = m_liveLate;
    m_liveLate = 0;
    for (int k = 0; k < 128; k++) {
        if (m_liveOn[k])
            pushCapture(CaptureEvent::NoteOn, m_player.position(), uint8_t(k), m_liveVelocity[k], 0,
                        0, CaptureEvent::Carried);
    }
    m_liveLate = late;
}

// Audio thread, after the transition and the seek: a requested count-in
// starts holding the song where the seek put it. Not at the transition:
// a Stop then Record inside one period never shows this thread Stopped.
void AudioEngine::applyCountInRequest()
{
    if (m_countInActive && m_countInState.load(std::memory_order_acquire) != m_countInTaken) {
        // The UI stopped, paused or replaced the running count-in. Stop and
        // Pause publish the transport first, so it is visible now: apply it
        // (and the seek a Stop leaves) before the held song renders a
        // callback it should not. A Stop then Play or Record inside one
        // period leaves the transport Playing: the seek already moved the
        // player, and a new request is taken below.
        m_countInActive = false;
        applyTransportTransition();
        applyPendingSeek();
    }
    if (m_appliedTransport != static_cast<int>(Transport::Playing) || !m_timeline)
        return;
    // The seqlock's read side (see m_countInState).
    uint32_t state = m_countInState.load(std::memory_order_acquire);
    while ((state & kCountInPhaseMask) == kCountInRequested) {
        uint64_t words[kCountInWords];
        for (size_t i = 0; i < kCountInWords; i++)
            words[i] = m_countInRequest[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t running = (state & ~kCountInPhaseMask) | kCountInRunning;
        if (m_countInState.compare_exchange_weak(state, running, std::memory_order_acq_rel,
                                                 std::memory_order_acquire)) {
            std::memcpy(&m_countIn, words, sizeof m_countIn);
            m_countInTaken = running;
            m_countInPos = 0;
            m_countInActive = true;
            break;
        }
    }
}

void AudioEngine::cancelCountIn()
{
    if (!m_countInActive)
        return;
    m_countInActive = false;
    uint32_t taken = m_countInTaken;
    m_countInState.compare_exchange_strong(taken, (taken & ~kCountInPhaseMask) | kCountInIdle,
                                           std::memory_order_acq_rel);
}

void AudioEngine::resetCountIn()
{
    m_countInActive = false;
    m_countInState.store(m_countInGen | kCountInIdle, std::memory_order_release);
}

// Audio thread. A wrap ends the chunk's first span at the loop end and
// starts the next at the loop start; a loop shorter than the chunk may
// wrap more than once, each extra pass a whole loop.
void AudioEngine::scheduleClicks(const MidiTimeline *tl, uint64_t p0, uint64_t p1, uint32_t wraps,
                                 uint64_t frame, uint32_t frameCount)
{
    if (wraps == 0) {
        queueClicks(tl, p0, p1, frame, frameCount);
        return;
    }
    uint64_t at = frame;
    queueClicks(tl, p0, tl->loopEndSample, at, frameCount);
    if (tl->loopEndSample > p0)
        at += tl->loopEndSample - p0;
    for (uint32_t w = 1; w < wraps; w++) {
        queueClicks(tl, tl->loopStartSample, tl->loopEndSample, at, frameCount);
        at += tl->loopEndSample - tl->loopStartSample;
    }
    queueClicks(tl, tl->loopStartSample, p1, at, frameCount);
}

void AudioEngine::queueCountInClicks(uint64_t from, uint64_t to, uint64_t frame,
                                     uint32_t frameCount)
{
    if (m_clickQueueCount >= kMaxClicksPerCallback)
        return;
    ClickGrid::Click clicks[kMaxClicksPerCallback];
    const size_t n = ClickGrid::countInClicksIn(m_countIn, from, to, clicks,
                                                kMaxClicksPerCallback - m_clickQueueCount);
    for (size_t i = 0; i < n; i++) {
        const uint64_t at = frame + (clicks[i].sample - from);
        if (at >= frameCount)
            break;
        m_clickQueue[m_clickQueueCount++] = {uint32_t(at), clicks[i].accent};
        m_clicksQueued++;
    }
}

void AudioEngine::queueClicks(const MidiTimeline *tl, uint64_t from, uint64_t to, uint64_t frame,
                              uint32_t frameCount)
{
    if (from >= to || m_clickQueueCount >= kMaxClicksPerCallback)
        return;
    ClickGrid::Click clicks[kMaxClicksPerCallback];
    const size_t n =
        tl->clickGrid.clicksIn(from, to, clicks, kMaxClicksPerCallback - m_clickQueueCount);
    for (size_t i = 0; i < n; i++) {
        const uint64_t at = frame + (clicks[i].sample - from);
        if (at >= frameCount)
            break;
        m_clickQueue[m_clickQueueCount++] = {uint32_t(at), clicks[i].accent};
        m_clicksQueued++;
    }
}

// Audio-thread: silence everything at once and drop preview bookkeeping,
// queued and active. The ringing click is cut but this callback's queued
// clicks are kept: process() resets the queue before scheduling, so a
// transition at the callback's start queues none, while the auto-stop
// inside the chunk loop keeps the clicks it rendered up to the stop.
void AudioEngine::cutClicks()
{
    m_click.cut();
    if (m_clickDelay && m_clickDelayLen > 0)
        std::fill(m_clickDelay.get(), m_clickDelay.get() + size_t(m_clickDelayLen) * 2, 0.0f);
}

void AudioEngine::cutAllSound()
{
    m4a_engine_all_sound_off(m_engine.get());
    m4a_engine_all_sound_off(m_liveEngine.get());
    cutClicks();
    m_timedActiveCount = 0;
    m_timedRead.store(m_timedWrite.load(std::memory_order_acquire), std::memory_order_release);
    forgetLiveNotes();
    m_previewTrack = -1;
    m_previewKey = -1;
}

void AudioEngine::applyMuteTransition()
{
    const uint32_t em = effectiveMuteMask();
    if (em == m_appliedMute)
        return;
    const uint32_t newlyMuted = em & ~m_appliedMute;
    for (int track = 0; track < MAX_TRACKS; track++) {
        if ((newlyMuted >> track) & 1) {
            m4a_engine_all_notes_off(m_engine.get(), track);
            m4a_engine_all_notes_off(m_liveEngine.get(), track);
        }
    }
    m_appliedMute = em;
}

void AudioEngine::applyPreviewNote()
{
    const uint64_t cmd = m_previewCmd.load();
    if (cmd == m_appliedPreview)
        return;
    m_appliedPreview = cmd;

    // A new preview releases the previous one so previews never stack.
    if (m_previewKey >= 0) {
        m4a_engine_note_off(m_liveEngine.get(), m_previewTrack, uint8_t(m_previewKey));
        m_previewTrack = -1;
        m_previewKey = -1;
    }
    const uint8_t track = (cmd >> 16) & 0x0F;
    const uint8_t key = (cmd >> 8) & 0x7F;
    const uint8_t velocity = cmd & 0xFF;
    const uint8_t volume = (cmd >> 24) & 0xFF;
    const uint8_t pan = (cmd >> 40) & 0xFF;
    if (velocity > 0) {
        // Live note: no timeline position for any overflow event it causes,
        // and it stays audible in the solo-overflow invert mode.
        m_liveEngine->polyEventClock = M4A_POLY_TICK_NONE;
        m_liveEngine->auditionNote = true;
        previewNoteOn(track, key, velocity, volume, pan);
        m_previewTrack = track;
        m_previewKey = key;
    }
}

void AudioEngine::previewNoteOn(uint8_t track, uint8_t key, uint8_t velocity, uint8_t volume,
                                uint8_t pan)
{
    TimelinePlayer::auditionNoteOn(m_liveEngine.get(), track, key, velocity,
                                   volume == 0xFF ? -1 : int(volume),
                                   pan == 0xFF ? M4A_AUDITION_PAN_NONE : int(pan) - 64);
}

void AudioEngine::applyTimedPreviews(uint32_t frameCount)
{
    const uint32_t w = m_timedWrite.load(std::memory_order_acquire);
    uint32_t r = m_timedRead.load(std::memory_order_relaxed);
    for (; r != w; r++) {
        const TimedPreview cmd = m_timedRing[r % kTimedRingSize];
        if (cmd.velocity == 0) {
            // Early release: the band no longer covers the note.
            releaseActive(cmd.track, cmd.key);
            continue;
        }
        startActive(cmd.track, cmd.key, cmd.velocity, cmd.volume, cmd.pan,
                    int64_t(cmd.durationSamples), /*held=*/false);
    }
    m_timedRead.store(r, std::memory_order_release);

    // Count down and release. Expiry lands at callback granularity, which is
    // plenty for an audition. Held (live) notes wait for their note-off.
    for (int i = 0; i < m_timedActiveCount;) {
        if (m_timedActive[i].held) {
            i++;
            continue;
        }
        m_timedActive[i].remaining -= frameCount;
        if (m_timedActive[i].remaining <= 0) {
            m4a_engine_note_off(m_liveEngine.get(), m_timedActive[i].track, m_timedActive[i].key);
            m_timedActive[i] = m_timedActive[--m_timedActiveCount];
        } else {
            i++;
        }
    }
}

void AudioEngine::startActive(uint8_t track, uint8_t key, uint8_t velocity, uint8_t volume,
                              uint8_t pan, int64_t remaining, bool held)
{
    // Retrigger a still-sounding key (note-off first — the engine stops
    // channels by track+key, so duplicates must never stack) and reuse its
    // slot; otherwise take a free slot, or steal: the timed preview closest
    // to its own note-off, and a held note (the oldest) only when every slot
    // is held — a band sweep must not cut what the keyboard plays.
    int slot = -1;
    for (int i = 0; i < m_timedActiveCount; i++) {
        if (m_timedActive[i].track == track && m_timedActive[i].key == key) {
            slot = i;
            break;
        }
    }
    if (slot < 0 && m_timedActiveCount < kTimedMaxActive) {
        slot = m_timedActiveCount++;
    } else {
        if (slot < 0) {
            slot = 0;
            for (int i = 1; i < m_timedActiveCount; i++) {
                const ActiveTimed &a = m_timedActive[i];
                const ActiveTimed &best = m_timedActive[slot];
                bool better;
                if (a.held != best.held)
                    better = !a.held;
                else if (!a.held)
                    better = a.remaining < best.remaining;
                else // older, wrap-safe
                    better = int32_t(a.order - best.order) < 0;
                if (better)
                    slot = i;
            }
        }
        m4a_engine_note_off(m_liveEngine.get(), m_timedActive[slot].track, m_timedActive[slot].key);
    }
    // Auditions are live notes: no timeline position for overflow events,
    // and they stay audible in the solo-overflow invert mode.
    m_liveEngine->polyEventClock = M4A_POLY_TICK_NONE;
    m_liveEngine->auditionNote = true;
    previewNoteOn(track, key, velocity, volume, pan);
    m_timedActive[slot] = {track, key, held, m_activeOrder++, remaining};
}

bool AudioEngine::releaseActive(uint8_t track, uint8_t key)
{
    for (int i = 0; i < m_timedActiveCount; i++) {
        if (m_timedActive[i].track == track && m_timedActive[i].key == key) {
            m4a_engine_note_off(m_liveEngine.get(), track, key);
            m_timedActive[i] = m_timedActive[--m_timedActiveCount];
            return true;
        }
    }
    return false;
}

// Cold: drop queued and sounding timed previews. Callers have already cut or
// released the engine's sound (or destroyed the engine), so no note-offs are
// owed; stale entries would otherwise cut a later playback note that lands on
// the same track and key.
void AudioEngine::clearTimedPreviews()
{
    m_timedRead.store(m_timedWrite.load());
    m_timedActiveCount = 0;
    forgetLiveNotes();
}

void AudioEngine::forgetLiveNotes()
{
    // The keys stay physically down, but nothing of theirs sounds any more:
    // their note-offs (and pedal-up) must find nothing to release. A take
    // records what was heard, so its held notes end here too.
    pushCapture(CaptureEvent::Cut, m_player.position());
    std::fill(std::begin(m_liveOn), std::end(m_liveOn), false);
    std::fill(std::begin(m_liveDown), std::end(m_liveDown), false);
    m_liveHeldLo.store(0, std::memory_order_relaxed);
    m_liveHeldHi.store(0, std::memory_order_relaxed);
}

void AudioEngine::syncLiveRoutes()
{
    const uint64_t packed = m_liveRoutes.load();
    if (packed == m_appliedLiveRoutes)
        return;
    m_appliedLiveRoutes = packed;
    // Skips anything but a valid packing, so a reserved CC never reaches
    // the routed path.
    MidiRoutes::unpackLaneTable(packed, m_liveRouteOf);
    m_liveRoutedLanes = 0;
    for (int cc = 0; cc < 128; cc++) {
        const int index = m_liveRouteOf[cc] == 0xFF ? -1 : MidiRoutes::laneIndex(m_liveRouteOf[cc]);
        if (index >= 0)
            m_liveRoutedLanes |= uint8_t(1u << index);
    }
}

void AudioEngine::applyMidiInput()
{
    // After the transport transition, the seek and a settled wrap: a fresh
    // start's Begin lands on the edit cursor it seeked to (the loop start,
    // when that is at or past the loop end).
    syncCapture();
    // Sound target: none without a song or with live play off; the input is
    // still drained so it never backs up.
    int target = m_liveTarget.load();
    if (!m_livePlay.load() || !m_timeline || target < 0 || target >= MAX_TRACKS)
        target = -1;

    const uint32_t panic = m_livePanicCmd.load();
    if (panic != m_appliedLivePanic) {
        m_appliedLivePanic = panic;
        imposeLiveRelease();
        m_liveSustain = false;
        // The latch stays: a panic (the menu's, or a port closing) concerns
        // notes, like the keyboard's own CC120/123, and the take goes on
        // recording the knobs' values to its end, so the song's events stay
        // held there. Outside a take there is no latch (the catch-all
        // below).
    }
    const uint32_t release = m_liveReleaseCmd.load();
    if (release != m_appliedLiveRelease) {
        m_appliedLiveRelease = release;
        imposeLiveRelease();
        releaseLiveLatch(m_player.position());
    }
    // A punch-out (or any disarm) ends the take's latch, as does a transport
    // that is no longer playing.
    if (!capturing())
        releaseLiveLatch(m_player.position());
    if (target != m_liveTrack) {
        imposeLiveRelease(); // on the old track
        // Hand the old track back to the song: the lanes and voice the
        // keyboard moved, as chased at the playhead; every other track and
        // parameter untouched. The latch is a subset of the touched lanes,
        // so that chase covers it too.
        if (m_liveTrack >= 0 && m_timeline) {
            TimelinePlayer::chaseTouched(m_engine.get(), m_timeline, m_player.position(),
                                         m_liveTrack, m_liveTouched);
            TimelinePlayer::chaseTouched(m_liveEngine.get(), m_timeline, m_player.position(),
                                         m_liveTrack, m_liveTouched);
        }
        m_liveTouched = TouchedLanes();
        dropLiveLatch();
        m_liveTrack = target;
    }

    syncLiveRoutes();
    if (MidiInputRing *ring = m_midiRing.load(std::memory_order_acquire)) {
        MidiMsg msg;
        // Bounded by a few periods (or callbacks, when the backend hands
        // over more than a period at once), so a stalled callback can't
        // throw a note far back.
        const long long cap =
            std::max(4LL * std::max(m_periodFrames, 1), 2LL * (long long)m_callbackFrames);
        while (ring->pop(&msg)) {
            // How long the message waited for this callback (measured to
            // its entry, the moment its stamp stands for): the take places
            // it back where it arrived.
            m_liveLate = 0;
            if (msg.arrivalNs > 0) {
                const double waited =
                    double(std::max<int64_t>(0, m_callbackNs - msg.arrivalNs)) * 1e-9;
                m_liveLate = uint32_t(std::min(std::llround(waited * m_sampleRate), cap));
            }
            handleLiveMessage(msg);
        }
        m_liveLate = 0;
    }
    publishLiveHeld();
}

void AudioEngine::handleLiveMessage(const MidiMsg &msg)
{
    // Omni (D2): the channel nibble is ignored. MidiInput::parse already
    // turned a velocity-0 note on into a note off.
    const uint8_t key = msg.d1 & 0x7F;
    switch (msg.status & 0xF0) {
    case 0x90: {
        const int fixed = m_liveFixedVelocity.load();
        const uint8_t velocity = fixed > 0 ? uint8_t(std::min(fixed, 127)) : msg.d2;
        // A re-press (a sustained key, or a doubled note on) retriggers.
        if (m_liveOn[key])
            applyLiveNote(key, 0);
        m_liveDown[key] = true;
        m_liveOn[key] = true;
        m_liveVelocity[key] = velocity;
        applyLiveNote(key, velocity);
        break;
    }
    case 0x80:
        m_liveDown[key] = false;
        // Under the pedal the note-off waits for pedal-up.
        if (m_liveOn[key] && !m_liveSustain) {
            m_liveOn[key] = false;
            applyLiveNote(key, 0);
        }
        break;
    case 0xB0:
        switch (msg.d1) {
        case 64: // sustain pedal
            if (msg.d2 >= 64)
                m_liveSustain = true;
            else
                liftLivePedal();
            break;
        case 121: // reset all controllers: the pedal is up, bend and lanes at rest
            liftLivePedal();
            applyLiveBend(0, /*reset=*/true);
            // J5: a routed lane the keyboard has moved on this target goes
            // back to the engine's track-init value. One its knob never
            // touched has nothing to reset, as a lane routed to none (MOD
            // included) has no control to: the song's MODT, TUNE or LFODL,
            // set once at the track's start, must not change under a
            // controller's preset-change CC121. The voice stays. Each reset is
            // captured flagged, and a take records it only on a lane it
            // already moved.
            for (int i = 0; i < MidiRoutes::kLaneCount; i++) {
                const uint8_t lane = MidiRoutes::kLanes[size_t(i)];
                if (((m_liveRoutedLanes >> i) & 1) && m_liveTouched.hasCc(lane))
                    applyLiveControl(lane, uint8_t(TimelinePlayer::ccDefault(lane)),
                                     /*reset=*/true);
            }
            break;
        case 120: // all sound off
        case 123: // all notes off
            // A panic: a pedal-up lost with them must not defer every later
            // note-off.
            releaseLiveNotes();
            m_liveSustain = false;
            break;
        default: {
            // A routed control (reserved CCs never route), scaled per lane
            // (D2): the knob's full travel covers the lane.
            const uint8_t lane = m_liveRouteOf[msg.d1 & 0x7F];
            const int v = msg.d2 & 0x7F;
            switch (lane) {
            case 0x01: // MOD: the LFO depth, onto the lane's range as drawn
                applyLiveControl(lane, uint8_t((v * m_liveModMax.load() + 63) / 127));
                break;
            case 0x14: // BENDR: 0..24 semitones
                applyLiveControl(lane, uint8_t((v * 24 + 63) / 127));
                break;
            case 0x16: // MODT: 0..2 in equal thirds (0-42 vibrato, 43-85
                       // tremolo, 86-127 auto-pan)
                applyLiveControl(lane, uint8_t((v * 3) / 128));
                break;
            case 0x07: // VOL
            case 0x0A: // PAN (64 is centre)
            case 0x15: // LFOS
            case 0x18: // TUNE (64 is centre)
            case 0x1A: // LFODL
                applyLiveControl(lane, uint8_t(v));
                break;
            default:
                break;
            }
            break;
        }
        }
        break;
    case 0xC0:
        applyLiveProgram(key);
        break;
    case 0xE0:
        applyLiveBend(int16_t((((msg.d2 & 0x7F) << 7) | (msg.d1 & 0x7F)) - 8192));
        break;
    }
}

void AudioEngine::applyLiveBend(int16_t bend, bool reset)
{
    // The whole track's bend, song notes included; the engine scales the
    // signed 14-bit value to its -64..63 and BENDR sets the range. Only a
    // move the take records counts as moved, or latches: one the full ring
    // dropped is heard and gone, like a move outside a take.
    const bool take = pushCapture(CaptureEvent::Bend, m_player.position(), 0, 0, 0, bend,
                                  reset ? CaptureEvent::Reset : 0);
    if (take && !reset)
        m_captureMoved.bend = true;
    if (m_liveTrack >= 0) {
        // Both engines: the live notes, and the song's own on the track
        // (the take records the lane for them too).
        m4a_engine_pitch_bend(m_engine.get(), m_liveTrack, bend);
        m4a_engine_pitch_bend(m_liveEngine.get(), m_liveTrack, bend);
        m_liveTouched.bend = true;
        m_liveBendValue = bend;
        // D3: the song's bend stops here until the pass ends. A reset only
        // holds a lane the take moved, the one place the take records it.
        if (take && m_captureMoved.bend) {
            m_liveLatch.track = m_liveTrack;
            m_liveLatch.lanes.bend = true;
        }
    }
}

void AudioEngine::applyLiveControl(uint8_t lane, uint8_t value, bool reset)
{
    // Captured as heard, whether or not it sounds (as notes are): the
    // lane's CC rides in the key.
    const bool take = pushCapture(CaptureEvent::Control, m_player.position(), lane, 0, 0, value,
                                  reset ? CaptureEvent::Reset : 0); // as for the bend
    if (take && !reset)
        m_captureMoved.setCc(lane);
    if (m_liveTrack >= 0) {
        m4a_engine_cc(m_engine.get(), m_liveTrack, lane, value);
        m4a_engine_cc(m_liveEngine.get(), m_liveTrack, lane, value);
        m_liveTouched.setCc(lane);
        m_liveCcValue[lane & 0x7F] = value;
        // As for the bend: latched by a sounding move in the take, or by a
        // reset of a lane the take moved.
        if (take && m_captureMoved.hasCc(lane)) {
            m_liveLatch.track = m_liveTrack;
            m_liveLatch.lanes.setCc(lane);
        }
    }
}

void AudioEngine::setLiveTarget(int track)
{
    // A move of the take's track waiting for its timeline keeps the old
    // index: the old timeline still has the track there, and updateTimeline
    // moves the target and the latch together with the new one.
    if (m_liveFollow.generation && track == m_liveFollow.to)
        track = m_liveFollow.from;
    m_liveTarget.store(track);
}

void AudioEngine::followLiveTrack(uint32_t generation, int from, int to)
{
    if (generation == 0 || from < 0 || from >= MAX_TRACKS || to < 0 || to >= MAX_TRACKS ||
        from == to)
        return;
    // Two moves before one rebuild: the target is still on the first's
    // origin.
    if (m_liveFollow.generation == generation && m_liveFollow.to == from)
        from = m_liveFollow.from;
    m_liveFollow = from == to ? LiveFollow() : LiveFollow{generation, from, to};
}

void AudioEngine::releaseLiveLatch(uint64_t pos)
{
    if (!m_liveLatch.any())
        return;
    if (m_timeline) {
        TimelinePlayer::chaseTouched(m_engine.get(), m_timeline, pos, m_liveLatch.track,
                                     m_liveLatch.lanes);
        TimelinePlayer::chaseTouched(m_liveEngine.get(), m_timeline, pos, m_liveLatch.track,
                                     m_liveLatch.lanes);
    }
    dropLiveLatch();
}

void AudioEngine::reapplyLiveLatch()
{
    if (!m_liveLatch.any())
        return;
    // A take disarmed since (the commit's own edit, Stop's or a punch-out's,
    // lands before the callback sees the disarm) keeps nothing: the chase
    // stands, as releaseLiveLatch would have left it.
    if (!capturing()) {
        dropLiveLatch();
        return;
    }
    const int track = m_liveLatch.track;
    const TouchedLanes &lanes = m_liveLatch.lanes;
    // In chase()'s order: the voice before the CCs.
    for (M4AEngine *engine : {m_engine.get(), m_liveEngine.get()}) {
        if (lanes.program)
            m4a_engine_program_change(engine, track, m_liveProgramValue);
        for (int cc = 0; cc < 128; cc++)
            if (lanes.hasCc(uint8_t(cc)))
                m4a_engine_cc(engine, track, uint8_t(cc), m_liveCcValue[cc]);
        if (lanes.bend)
            m4a_engine_pitch_bend(engine, track, m_liveBendValue);
    }
}

void AudioEngine::applyLiveProgram(uint8_t program)
{
    // J3: the data byte is the voice slot. Past the voicegroup's last voice
    // there is nothing to play: ignored, neither heard nor recorded, and
    // counted for the status bar where it would have mattered (a sound
    // target, or a take). The count in effect goes into the report with it,
    // so a tab switch before the UI polls can't name the wrong range.
    const int voices = m_liveVoiceCount.load();
    if (int(program) >= voices) {
        if (m_liveTrack < 0 && !capturing())
            return;
        m_liveIgnoredSeq = (m_liveIgnoredSeq + 1) & 0xFFFF;
        if (m_liveIgnoredSeq == 0)
            m_liveIgnoredSeq = 1; // 0 stays "none yet"
        m_liveIgnoredProgram.store(m_liveIgnoredSeq << 16 | uint32_t(voices) << 8 | program,
                                   std::memory_order_relaxed);
        return;
    }
    // Captured whether or not it sounds, as the other lanes are. Only a
    // change the take records latches. m_captureMoved has no voice to keep:
    // it gates CC121's recorded resets, and those leave the voice alone (J5).
    const bool take = pushCapture(CaptureEvent::Program, m_player.position(), 0, 0, 0, program);
    if (m_liveTrack < 0)
        return;
    m4a_engine_program_change(m_engine.get(), m_liveTrack, program);
    m4a_engine_program_change(m_liveEngine.get(), m_liveTrack, program);
    m_liveTouched.program = true;
    m_liveProgramValue = program; // for reapplyLiveLatch
    // D3: the song's program changes on the track stop here until the pass
    // ends, as the bend and CC lanes do.
    if (take) {
        m_liveLatch.track = m_liveTrack;
        m_liveLatch.lanes.program = true;
    }
}

void AudioEngine::applyLiveNote(uint8_t key, uint8_t velocity)
{
    // Captured whether or not it sounds: live play off (or no sound target)
    // still records.
    pushCapture(velocity > 0 ? CaptureEvent::NoteOn : CaptureEvent::NoteOff, m_player.position(),
                key, velocity);
    if (m_liveTrack < 0)
        return;
    if (velocity > 0)
        startActive(uint8_t(m_liveTrack), key, velocity, 0xFF, 0xFF, 0, /*held=*/true);
    else
        releaseActive(uint8_t(m_liveTrack), key);
}

void AudioEngine::imposeLiveRelease()
{
    // Nobody played these note-offs: a take ends its held notes here
    // unshifted, as at a cut, and the offs that follow match nothing.
    pushCapture(CaptureEvent::Cut, m_player.position());
    releaseLiveNotes();
}

void AudioEngine::releaseLiveNotes()
{
    for (int k = 0; k < 128; k++) {
        if (m_liveOn[k]) {
            m_liveOn[k] = false;
            applyLiveNote(uint8_t(k), 0);
        }
        m_liveDown[k] = false;
    }
}

void AudioEngine::liftLivePedal()
{
    if (m_liveSustain) {
        for (int k = 0; k < 128; k++) {
            if (m_liveOn[k] && !m_liveDown[k]) {
                m_liveOn[k] = false;
                applyLiveNote(uint8_t(k), 0);
            }
        }
    }
    m_liveSustain = false;
}

void AudioEngine::publishLiveHeld()
{
    uint64_t mask[2] = {0, 0};
    for (int i = 0; i < m_timedActiveCount; i++) {
        const ActiveTimed &a = m_timedActive[i];
        if (a.held && int(a.track) == m_liveTrack)
            mask[a.key >> 6] |= uint64_t(1) << (a.key & 63);
    }
    m_liveHeldLo.store(mask[0], std::memory_order_relaxed);
    m_liveHeldHi.store(mask[1], std::memory_order_relaxed);
}

bool AudioEngine::capturing() const
{
    return m_captureBegun != 0 && m_captureBegun == m_captureGen.load() && m_timeline &&
           m_appliedTransport == static_cast<int>(Transport::Playing) && !m_countInActive;
}

void AudioEngine::syncCapture()
{
    const uint32_t gen = m_captureGen.load();
    if (gen == m_captureBegun)
        return;
    // A new arm (or a disarm). It begins at the first callback that plays;
    // the take before it, if any, has ended, and its latch with it.
    releaseLiveLatch(m_player.position());
    // A take that ends here holds the song's end at least this far: the
    // commit that grows the song lands a callback or more later. Only while
    // Playing (a Pause keeps it, Play resumes without a seek): a stop that
    // lands with its seek in one callback has already cleared it, and the
    // cursor is no take's end.
    if (m_captureBegun && m_appliedTransport == static_cast<int>(Transport::Playing))
        m_heldEnd = m_player.position();
    m_captureBegun = 0;
    // Another arm's take has its own mask (or none). A disarm keeps the
    // ended take's until its commit lands (setPunchMask).
    if (gen != 0)
        dropPunchMask();
    // A count-in holds the Begin back until the song starts (finishCountIn).
    if (gen == 0 || !m_timeline || m_appliedTransport != static_cast<int>(Transport::Playing) ||
        m_countInActive)
        return;
    m_captureBegun = gen;
    m_heldEnd = 0;
    m_captureSegment = 0;
    m_captureMoved = TouchedLanes();
    // The clock first: a commit that reads it once the Begin is visible
    // must not see the previous take's position.
    publishCaptureClock();
    pushCapture(CaptureEvent::Begin, m_player.position());
    loadPunchMask(gen);
}

bool AudioEngine::readPunchRequest(PunchRequest *out) const
{
    // The UI writes a handful of stores between the bumps: a few tries
    // ride out one in flight; a writer preempted mid-way waits for the next
    // callback.
    for (int attempt = 0; attempt < 16; attempt++) {
        const uint32_t seq = m_punchSeq.load(std::memory_order_acquire);
        if (seq & 1)
            continue;
        PunchRequest r;
        r.seq = seq;
        r.generation = m_punchGen.load(std::memory_order_relaxed);
        r.track = m_punchTrack.load(std::memory_order_relaxed);
        r.inTick = m_punchIn.load(std::memory_order_relaxed);
        r.outTick = m_punchOut.load(std::memory_order_relaxed);
        r.ending = m_punchEnding.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (m_punchSeq.load(std::memory_order_relaxed) == seq) {
            *out = r;
            return true;
        }
    }
    return false;
}

void AudioEngine::dropPunchMask()
{
    m_punchMask = NoteMask();
    m_punchMaskGen = 0;
    m_punchLoadPending = 0;
}

void AudioEngine::loadPunchMask(uint32_t generation)
{
    dropPunchMask();
    PunchRequest r;
    if (!readPunchRequest(&r)) {
        m_punchLoadPending = generation; // the next callback's applyPunchMask
        return;
    }
    if (r.generation == generation)
        loadPunchMask(r);
}

void AudioEngine::loadPunchMask(const PunchRequest &request)
{
    m_punchSeqSeen = request.seq;
    m_punchMask = NoteMask();
    m_punchMask.track = request.track;
    m_punchMask.inTick = request.inTick;
    m_punchMask.outTick = request.outTick;
    if (request.generation == 0 || m_punchMask.track < 0 || m_punchMask.track >= MAX_TRACKS ||
        !m_punchMask.any()) {
        m_punchMask = NoteMask();
        return;
    }
    m_punchMaskGen = request.generation;
    placePunchMask();
}

void AudioEngine::placePunchMask()
{
    if (!m_punchMask.any() || !m_timeline)
        return;
    m_punchMask.inSample = m_timeline->sampleForTick(m_punchMask.inTick);
    m_punchMask.outSample = m_timeline->sampleForTick(m_punchMask.outTick);
    // Where the player is now, the range's start hasn't released the track
    // yet this pass (dispatchDue does, at once if it is inside the range).
    m_punchMask.cut = false;
}

void AudioEngine::applyPunchMask()
{
    if (!m_punchMaskGen && !m_punchLoadPending)
        return;
    if (!m_punchLoadPending && m_punchSeq.load(std::memory_order_acquire) == m_punchSeqSeen)
        return;
    PunchRequest r;
    if (!readPunchRequest(&r))
        return; // the UI is mid-write: next callback
    if (const uint32_t pending = std::exchange(m_punchLoadPending, 0)) {
        // A Begin's load that met a torn read: from here on.
        if (capturing() && m_captureBegun == pending && r.generation == pending)
            loadPunchMask(r);
        return;
    }
    m_punchSeqSeen = r.seq;
    if (r.generation != m_punchMaskGen) {
        dropPunchMask(); // cleared, or another take's
        return;
    }
    // The same take's range narrowed to what its commit replaces (the
    // track follows the take on its own, followLiveTrack). Inside the old
    // range, so a pass that released the track at its start already did.
    m_punchMask.inTick = r.inTick;
    m_punchMask.outTick = r.outTick;
    if (!m_punchMask.any() || !m_timeline) {
        dropPunchMask();
        return;
    }
    m_punchMask.inSample = m_timeline->sampleForTick(r.inTick);
    m_punchMask.outSample = m_timeline->sampleForTick(r.outTick);
}

bool AudioEngine::pushCapture(uint8_t kind, uint64_t samplePos, uint8_t key, uint8_t velocity,
                              uint64_t resumePos, int16_t value, uint8_t flags)
{
    if (!capturing())
        return false;
    const uint32_t w = m_captureWrite.load(std::memory_order_relaxed);
    // A knob streams far faster than anyone plays notes: bend and lane moves
    // stop short of the ring's last kCaptureReserve slots, which only notes,
    // cuts and boundaries take, so a flood of moves the UI can't drain in
    // time loses moves before it loses a note. A program change is a
    // press, like a note: it may take them.
    const bool move = kind == CaptureEvent::Bend || kind == CaptureEvent::Control;
    const uint32_t room = move ? kCaptureRingSize - kCaptureReserve : kCaptureRingSize;
    if (w - m_captureRead.load(std::memory_order_acquire) >= room) {
        m_captureDrops.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    CaptureEvent &ev = m_captureRing[w % kCaptureRingSize];
    ev.samplePos = samplePos;
    ev.resumePos = resumePos;
    ev.generation = m_captureBegun;
    ev.segment = m_captureSegment;
    ev.kind = kind;
    ev.key = key;
    ev.velocity = velocity;
    ev.value = value;
    ev.flags = flags;
    ev.lateSamples = kind == CaptureEvent::NoteOn || kind == CaptureEvent::NoteOff || move ||
                             kind == CaptureEvent::Program
                         ? m_liveLate
                         : 0;
    m_captureWrite.store(w + 1, std::memory_order_release);
    return true;
}

void AudioEngine::captureBoundary(uint64_t from, uint64_t to)
{
    if (!capturing())
        return;
    m_captureSegment++;
    pushCapture(CaptureEvent::Boundary, from, 0, 0, to);
}

void AudioEngine::settleLoopWrap()
{
    // Before the input is stamped: a player at or past the loop end renders
    // nothing of where it is, so what this callback captures belongs after
    // the wrap.
    // A count-in holds the song where it will start, which may be past the
    // loop end (a seek during it): it wraps when it starts (finishCountIn).
    if (m_appliedTransport != static_cast<int>(Transport::Playing) || !m_timeline ||
        m_countInActive)
        return;
    const uint64_t from = m_player.position();
    const uint32_t wraps = m_player.wrapCount();
    m_player.settleWrap(m_engine.get(), m_timeline, m_loopEnabled.load(), m_appliedMute,
                        &m_liveLatch, &m_punchMask);
    if (m_player.wrapCount() != wraps)
        captureBoundary(from, m_timeline->loopStartSample);
}

void AudioEngine::publishCaptureClock()
{
    m_captureClock.store((uint64_t(m_captureSegment) << kCaptureClockPosBits) |
                             (m_player.position() & kCaptureClockPosMask),
                         std::memory_order_release);
}

bool AudioEngine::popCapture(CaptureEvent *out)
{
    const uint32_t r = m_captureRead.load(std::memory_order_relaxed);
    if (r == m_captureWrite.load(std::memory_order_acquire))
        return false;
    *out = m_captureRing[r % kCaptureRingSize];
    m_captureRead.store(r + 1, std::memory_order_release);
    return true;
}

void AudioEngine::holdDeviceForTest(bool hold)
{
    if (!m_device || hold == m_deviceHeldForTest)
        return;
    m_deviceHeldForTest = hold;
    if (hold) {
        ma_device_stop(m_device);
        m_deviceStarted = false;
        drainPendingTimeline(true); // the harness reads the engine as the UI left it
    } else {
        m_midCallbackForTest = nullptr; // never on the real audio thread
        m_deviceStarted = ma_device_start(m_device) == MA_SUCCESS;
    }
}

void AudioEngine::pumpForTest(uint32_t frames, std::vector<float> *captured, uint32_t chunk)
{
    if (!m_deviceHeldForTest || !m_engine)
        return;
    chunk = std::max<uint32_t>(chunk, 1);
    std::vector<float> out(size_t(chunk) * 2);
    const bool wasPumping = std::exchange(m_pumpingForTest, true); // a callback is in flight
    while (frames > 0) {
        const uint32_t n = std::min(frames, chunk);
        process(out.data(), n);
        if (captured)
            captured->insert(captured->end(), out.begin(), out.begin() + n * 2);
        frames -= n;
    }
    m_pumpingForTest = wasPumping;
}

void AudioEngine::applyPreviewVoice()
{
    const uint64_t cmd = m_previewVoiceCmd.load();
    if (cmd == m_appliedPreviewVoice)
        return;
    m_appliedPreviewVoice = cmd;

    M4AEngine *engine = m_previewEngine.get();
    if (m_previewVoiceKey >= 0) {
        m4a_engine_note_off(engine, 0, uint8_t(m_previewVoiceKey));
        m_previewVoiceKey = -1;
    }
    const uint8_t voice = (cmd >> 16) & 0x7F;
    const uint8_t key = (cmd >> 8) & 0x7F;
    const uint8_t velocity = cmd & 0xFF;
    if (velocity > 0 && previewVoices() != nullptr) {
        m4a_engine_program_change(engine, 0, voice);
        m4a_engine_note_on(engine, 0, key, velocity);
        m_previewVoiceKey = key;
    }
}

void AudioEngine::applyPolyDebug()
{
    // Compared against the live engine field, not an applied-state shadow:
    // loadSong's engine reinit clears polyDebugInvert, and this re-asserts
    // the desired mode on the next callback (session-sticky semantics).
    const bool invert = m_polyInvert.load();
    if (invert != m_engine->polyDebugInvert)
        m4a_engine_set_poly_debug_invert(m_engine.get(), invert);

    const uint32_t resetGen = m_polyResetCmd.load();
    if (resetGen != m_appliedPolyReset) {
        m_appliedPolyReset = resetGen;
        m4a_engine_reset_poly_stats(m_engine.get());
    }
}

void AudioEngine::process(float *interleavedOut, uint32_t frameCount)
{
    // Transition before pending seek: a Stop rewinds the player, so a seek
    // requested after stop() (play-from-cursor) must land on top of the
    // rewind, not under it.
    // The callback's entry: what applyMidiInput measures a message's wait
    // against.
    m_callbackNs = midiClockNs();
    m_callbackFrames = frameCount;
    applyTransportTransition();
    if (m_midCallbackForTest)
        std::exchange(m_midCallbackForTest, nullptr)(); // harness only (device held)
    applyPendingTimeline();
    applyPendingSeek();
    applyCountInRequest();
    applyPunchMask();
    applyMuteTransition();
    applyPreviewNote();
    applyTimedPreviews(frameCount);
    settleLoopWrap();
    applyMidiInput();
    applyPreviewVoice();
    m_audition.apply(m_previewEngine.get(), kAuditionTrack);
    applyPolyDebug();

    // Voice edits: tracks hold a ToneData copy taken at program change, so a
    // scalar edit isn't heard until the copies are refreshed.
    const uint32_t refreshGen = m_refreshVoicesCmd.load();
    if (refreshGen != m_appliedRefreshVoices) {
        m_appliedRefreshVoices = refreshGen;
        m4a_engine_refresh_voices(m_engine.get());
        m4a_engine_refresh_voices(m_liveEngine.get());
    }

    M4AEngine *engine = m_engine.get();
    const float gain = m_outputGain.load();
    const float clickGain = gain * m_metronomeVolume.load();
    const bool metronomeOn = m_metronomeOn.load() && clickGain > 0.0f;
    // The count-in clicks whether or not the metronome is on (M5).
    const bool countInClicks = clickGain > 0.0f;
    m_clickQueueCount = 0;
    uint32_t done = 0;
    uint32_t wrapsBefore = m_player.wrapCount();

    while (done < frameCount) {
        uint32_t n = std::min(frameCount - done, m_bufCapacity);
        const MidiTimeline *tl = m_timeline;
        const bool playing =
            m_appliedTransport == static_cast<int>(Transport::Playing) && tl != nullptr;
        if (playing && m_countInActive && m_countInPos >= m_countIn.lengthSamples) {
            finishCountIn(); // defensive: a count-in ends as its last frame renders
            wrapsBefore = m_player.wrapCount();
        }

        if (playing && m_countInActive) {
            // The song holds at its start; the engine runs on for live play.
            n = uint32_t(std::min<uint64_t>(n, m_countIn.lengthSamples - m_countInPos));
            m4a_engine_process(engine, m_bufL.get(), m_bufR.get(), int(n));
            drainCostHistory(false, 0, 0, n, tl);
            if (countInClicks)
                queueCountInClicks(m_countInPos, m_countInPos + n, done, frameCount);
            m_countInPos += n;
        } else if (playing) {
            const bool looping = m_loopEnabled.load();
            const uint64_t p0 = m_player.position();
            const uint32_t w0 = m_player.wrapCount();
            if (m_costStart != CostStart::None) {
                m_player.costSongStart(engine, tl, m_costStart == CostStart::Continue);
                m_costStart = CostStart::None;
            }
            // The only latched render: every offline path passes none.
            m_player.render(engine, tl, m_bufL.get(), m_bufR.get(), n, looping, m_appliedMute,
                            &m_liveLatch, &m_punchMask);
            drainCostHistory(true, p0, m_player.position(), n, tl);
            if (metronomeOn)
                scheduleClicks(tl, p0, m_player.position(), m_player.wrapCount() - w0, done,
                               frameCount);

            // Auto-stop a non-looping song after the tail rings out. A take
            // capturing holds the end off: an overdub's until it is stopped,
            // a punch take's to its out point (past it nothing records). A
            // take that just ended holds it to where it ended (m_heldEnd).
            // The test is this callback's latch, not capturing(): an arm
            // change landing since syncCapture would read as no take while
            // m_heldEnd is still unset. Here (Playing, no count-in) a Begun
            // take is one syncCapture has not ended, which sets m_heldEnd.
            uint64_t end = std::max(tl->lengthSamples, m_heldEnd);
            if (m_captureBegun)
                end = m_punchMaskGen == m_captureBegun && m_punchMask.any()
                          ? std::max(end, m_punchMask.outSample)
                          : UINT64_MAX;
            if (!(looping && tl->hasLoop()) && end != UINT64_MAX &&
                m_player.position() > end + uint64_t(kTailSeconds * m_sampleRate)) {
                m_transport.store(static_cast<int>(Transport::Stopped));
                m_transportSeq.fetch_add(1); // the UI waits for this playhead too
                applyTransportTransition();
            }
        } else {
            // Idle: keep processing so releases and reverb ring out.
            m4a_engine_process(engine, m_bufL.get(), m_bufR.get(), int(n));
            drainCostHistory(false, 0, 0, n, tl);
        }

        // The audition instance is mixed on top so voice previews are heard
        // as they would sound in the song, without touching playback state.
        m4a_engine_process(m_previewEngine.get(), m_pvL.get(), m_pvR.get(), int(n));
        // And the live instance: the keyboard and the roll's previews.
        m4a_engine_process(m_liveEngine.get(), m_lvL.get(), m_lvR.get(), int(n));

        for (uint32_t i = 0; i < n; i++) {
            interleavedOut[(done + i) * 2] = (m_bufL[i] + m_pvL[i] + m_lvL[i]) * gain;
            interleavedOut[(done + i) * 2 + 1] = (m_bufR[i] + m_pvR[i] + m_lvR[i]) * gain;
        }
        done += n;
        // The song starts on the frame after the count-in's last. A wrap it
        // settles there comes before the take's Begin: no Boundary for it.
        if (m_countInActive && m_countInPos >= m_countIn.lengthSamples) {
            finishCountIn();
            wrapsBefore = m_player.wrapCount();
        }
    }
    m_tap.write(interleavedOut, frameCount);
    // The metronome goes in after the tap (M8): meters and plugins hear only
    // the song.
    if (m_clickDelayLen > 0) {
        // In pieces of the scratch: each piece renders its own triggers
        // (sorted by frame, re-based to the piece), then goes through the
        // delay line: out what went in m_clickDelayLen frames ago, in what
        // this piece rendered.
        float *scratch = m_clickScratch.get();
        float *delay = m_clickDelay.get();
        uint32_t trigger = 0;
        for (uint32_t c0 = 0; c0 < frameCount; c0 += kClickScratchFrames) {
            const uint32_t n = std::min(frameCount - c0, kClickScratchFrames);
            uint32_t count = 0;
            for (; trigger + count < m_clickQueueCount &&
                   m_clickQueue[trigger + count].frame < c0 + n;
                 count++)
                m_clickQueue[trigger + count].frame -= c0;
            std::fill(scratch, scratch + size_t(n) * 2, 0.0f);
            m_click.render(scratch, n, m_clickQueue + trigger, count, clickGain);
            trigger += count;
            for (uint32_t i = 0; i < n; i++) {
                float *slot = delay + size_t(m_clickDelayPos) * 2;
                interleavedOut[(c0 + i) * 2] += slot[0];
                interleavedOut[(c0 + i) * 2 + 1] += slot[1];
                slot[0] = scratch[i * 2];
                slot[1] = scratch[i * 2 + 1];
                if (++m_clickDelayPos == m_clickDelayLen)
                    m_clickDelayPos = 0;
            }
        }
    } else {
        m_click.render(interleavedOut, frameCount, m_clickQueue, m_clickQueueCount, clickGain);
    }
    m_clickQueueCount = 0;

    // A take's segment ends at every loop wrap this callback rendered.
    for (uint32_t w = wrapsBefore; w != m_player.wrapCount(); w++)
        captureBoundary(m_timeline->loopEndSample, m_timeline->loopStartSample);
    if (capturing())
        publishCaptureClock();
    m_playhead.store(m_player.position());
    // After the playhead: a UI that sees its request applied reads this
    // callback's playhead or a later one (transportPending).
    m_appliedTransportSeq.store(m_seenTransportSeq, std::memory_order_release);

    int pcm = 0;
    for (int i = 0; i < engine->maxPcmChannels; i++) {
        if (engine->pcmChannels[i].status & CHN_ON)
            pcm++;
    }
    int cgb = 0;
    for (int i = 0; i < MAX_CGB_CHANNELS; i++) {
        if (engine->cgbChannels[i].status & CHN_ON)
            cgb++;
    }
    m_activePcm.store(pcm);
    m_activeCgb.store(cgb);
    int live = 0;
    for (int i = 0; i < m_liveEngine->maxPcmChannels; i++) {
        if (m_liveEngine->pcmChannels[i].status & CHN_ON)
            live++;
    }
    m_activeLivePcm.store(live);
    publishCpuCost();
}

// Audio thread (or the UI thread with the device parked): the seqlock's
// write side. The engine's cost fields are plain struct writes made by
// m4a_engine_process on this thread, so only this thread reads them.
void AudioEngine::publishCpuCost()
{
    const M4AEngine *engine = m_engine.get();
    const M4AFrameCost &last = engine->frameCost;
    const M4AFrameCost &peak = engine->frameCostMax;
    const uint32_t seq = m_cpuSeq.load(std::memory_order_relaxed);
    m_cpuSeq.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    const int32_t lastTerms[4] = {last.sequencer, last.cgb, last.mixer, last.total};
    const int32_t peakTerms[4] = {peak.sequencer, peak.cgb, peak.mixer, peak.total};
    for (int i = 0; i < 4; i++) {
        m_cpuLast[i].store(lastTerms[i], std::memory_order_relaxed);
        m_cpuPeak[i].store(peakTerms[i], std::memory_order_relaxed);
    }
    m_cpuFlags.store(uint8_t((last.valid ? kCpuValid : 0) |
                             (last.sequencerEstimated ? kCpuEstimated : 0) |
                             (peak.valid ? kCpuPeakValid : 0)),
                     std::memory_order_relaxed);
    // The peak's place, when the history saw the engine's peak frame play.
    m_cpuPeakAt.store(peak.valid && peak.total == m_costPeakSeen ? m_costPeakAt : -1.0,
                      std::memory_order_relaxed);
    m_cpuSeq.store(seq + 2, std::memory_order_release);
}

void AudioEngine::drainCostHistory(bool record, uint64_t p0, uint64_t p1, uint32_t frames,
                                   const MidiTimeline *tl)
{
    const M4AEngine *engine = m_engine.get();
    const uint32_t seq = engine->costHistorySeq; // this thread writes it
    uint32_t from = m_costSeqSeen;
    if (seq - from > uint32_t(M4A_COST_HISTORY))
        from = seq - uint32_t(M4A_COST_HISTORY); // older entries were overwritten
    m_costSeqSeen = seq;
    if (from == seq)
        return;
    uint64_t span = m_cpuHistSpan.load(std::memory_order_relaxed);
    uint32_t base = uint32_t(span >> 32), head = uint32_t(span);
    const auto toSeconds = [this](double samples) {
        return m_sampleRate > 0.0 ? samples / m_sampleRate : 0.0;
    };
    for (uint32_t s = from; s != seq; s++) {
        const uint32_t i = s & uint32_t(M4A_COST_HISTORY - 1);
        const M4AFrameCost &c = engine->costHistory[i];
        // A new epoch: the engine's peak restarted (play from stop, a
        // Reset, a configuration change), and the history with it.
        if (engine->costHistoryEpoch[i] != m_costEpochSeen) {
            m_costEpochSeen = engine->costHistoryEpoch[i];
            m_costPeakSeen = -1;
            m_costPeakAt = -1.0;
            base = head;
        }
        if (!c.valid)
            continue;
        // Where the frame played: back from the render's end by the GBA
        // clock, inside the render's span. Across a loop wrap the span is
        // p0 to the loop end, then the loop start to p1.
        double pos = double(p1);
        if (record) {
            const double behind =
                double(engine->gba.now - engine->costHistoryStamp[i]) * m_sampleRate / GBA_CPU_HZ;
            const double elapsed = std::clamp(double(frames) - behind, 0.0, double(frames));
            pos = double(p0) + elapsed;
            if (p1 >= p0) {
                pos = std::clamp(pos, double(p0), double(p1));
            } else if (tl && tl->hasLoop()) {
                const double loopEnd = double(tl->loopEndSample);
                const double loopStart = double(tl->loopStartSample);
                pos = pos < loopEnd
                          ? std::clamp(pos, double(p0), loopEnd)
                          : std::clamp(loopStart + (pos - loopEnd), loopStart, double(p1));
            } else {
                pos = double(p1);
            }
        }
        if (c.total > m_costPeakSeen) {
            m_costPeakSeen = c.total;
            m_costPeakAt = record ? toSeconds(pos) : -1.0;
        }
        if (!record)
            continue;
        CpuHistSlot &slot = m_cpuHist[head & (kCpuHistCapacity - 1)];
        const int32_t terms[4] = {c.sequencer, c.cgb, c.mixer, c.total};
        for (int t = 0; t < 4; t++)
            slot.terms[t].store(terms[t], std::memory_order_relaxed);
        slot.seconds.store(toSeconds(pos), std::memory_order_relaxed);
        head++;
    }
    const uint64_t next = (uint64_t(base) << 32) | head;
    if (next != span)
        m_cpuHistSpan.store(next, std::memory_order_release);
}

void AudioEngine::clearCostHistory()
{
    const M4AEngine *engine = m_engine.get();
    m_costSeqSeen = engine ? engine->costHistorySeq : 0;
    m_costEpochSeen = engine ? engine->costEpoch : 0;
    m_costPeakSeen = -1;
    m_costPeakAt = -1.0;
    const uint32_t head = uint32_t(m_cpuHistSpan.load(std::memory_order_relaxed));
    m_cpuHistSpan.store((uint64_t(head) << 32) | head, std::memory_order_release);
}

uint64_t AudioEngine::cpuHistory(std::vector<CpuHistoryEntry> &out) const
{
    out.clear();
    const uint64_t span = m_cpuHistSpan.load(std::memory_order_acquire);
    const uint32_t base = uint32_t(span >> 32), head = uint32_t(span);
    const uint32_t count = std::min<uint32_t>(head - base, uint32_t(kCpuHistoryFrames));
    out.resize(count);
    for (uint32_t k = 0; k < count; k++) {
        const CpuHistSlot &slot = m_cpuHist[(head - count + k) & (kCpuHistCapacity - 1)];
        for (int t = 0; t < 4; t++)
            out[k].terms[t] = slot.terms[t].load(std::memory_order_relaxed);
        out[k].seconds = slot.seconds.load(std::memory_order_relaxed);
    }
    // Whatever the writer lapped while this copied is dropped; a clear
    // meanwhile empties the copy (the next read has the new history).
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint64_t after = m_cpuHistSpan.load(std::memory_order_relaxed);
    if ((after >> 32) != (span >> 32)) {
        out.clear();
        return after;
    }
    // The writer may also be part-way through a batch it has not published
    // yet (up to one engine history's worth): count those as written too.
    const uint32_t written = uint32_t(after) - head + uint32_t(M4A_COST_HISTORY);
    const uint32_t room = kCpuHistCapacity - count;
    if (written > room)
        out.erase(out.begin(), out.begin() + std::min<uint32_t>(count, written - room));
    return span;
}

void AudioEngine::clearCpuCost()
{
    const uint32_t seq = m_cpuSeq.load(std::memory_order_relaxed);
    m_cpuSeq.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    for (int i = 0; i < 4; i++) {
        m_cpuLast[i].store(0, std::memory_order_relaxed);
        m_cpuPeak[i].store(0, std::memory_order_relaxed);
    }
    m_cpuFlags.store(0, std::memory_order_relaxed);
    m_cpuPeakAt.store(-1.0, std::memory_order_relaxed);
    m_cpuSeq.store(seq + 2, std::memory_order_release);
    m_lastCpuSnapshot = CpuSnapshot();
    clearCostHistory();
}

AudioEngine::CpuSnapshot AudioEngine::cpuSnapshot() const
{
    // The read side: retry while the callback is mid-write. A callback
    // publishes once per period, so a retry or two always lands; past a
    // handful the last consistent snapshot stands in rather than spin.
    for (int attempt = 0; attempt < 16; attempt++) {
        const uint32_t seq = m_cpuSeq.load(std::memory_order_acquire);
        if (seq & 1)
            continue;
        CpuSnapshot s;
        for (int i = 0; i < 4; i++) {
            s.last[i] = m_cpuLast[i].load(std::memory_order_relaxed);
            s.peak[i] = m_cpuPeak[i].load(std::memory_order_relaxed);
        }
        const uint8_t flags = m_cpuFlags.load(std::memory_order_relaxed);
        s.peakAtSeconds = m_cpuPeakAt.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (m_cpuSeq.load(std::memory_order_relaxed) != seq)
            continue;
        s.valid = flags & kCpuValid;
        s.estimated = flags & kCpuEstimated;
        s.peakValid = flags & kCpuPeakValid;
        m_lastCpuSnapshot = s;
        return s;
    }
    return m_lastCpuSnapshot;
}

void AudioEngine::resetCpuPeak()
{
    // Only raises the engine's flag; the next SoundMain clears the peak on
    // the audio thread.
    if (m_engine)
        m4a_engine_reset_frame_cost_max(m_engine.get());
}
