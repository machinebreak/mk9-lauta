/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#if defined(__APPLE__)
#include <rex/thread.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

#include <rex/assert.h>
#include <rex/audio/conversion.h>
#include <rex/audio/downmix.h>
#include <rex/audio/flags.h>
#include <rex/audio/sdl/sdl_audio_driver.h>
#include <rex/cvar.h>
#include <rex/dbg.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#include <SDL3/SDL.h>

REXCVAR_DEFINE_BOOL(audio_mute, false, "Audio", "Mute audio output");
REXCVAR_DEFINE_INT32(audio_sdl_burst_frames, 0, "Audio",
                     "Diagnostic: the SDL driver pulls the game's frames N at a time, with N "
                     "releases in a row, like the Switch driver with 4-frame buffers; "
                     "0 or 1 = one by one, as usual");
// macOS: on by default. Core Audio asks for its buffers in large pieces, so releasing the semaphore on consumption
// handed the game its frames in bursts, and MK9's FMOD (through the game's XAudio) then took only a fraction of its
// voices' XMA output: 0.1-0.6 s of it every 5 s, the menus' music slowed down and garbled (2026-12-21). One frame
// every 5.333 ms, as the Switch's driver does, gives them exactly 5 s every 5 s.
#if defined(__APPLE__)
#define REX_AUDIO_SDL_PUMP_DEFAULT true
#else
#define REX_AUDIO_SDL_PUMP_DEFAULT false
#endif
REXCVAR_DEFINE_BOOL(audio_sdl_pump, REX_AUDIO_SDL_PUMP_DEFAULT, "Audio",
                    "Diagnostic: a thread requests a game frame every 5.333 ms (like the pump of the "
                    "Switch driver) and SDL stops releasing the semaphore on consumption");
REXCVAR_DEFINE_INT32(audio_dump_output_s, 0, "Audio",
                     "Diagnostic: seconds of what the SDL driver delivers to the device (including the "
                     "silences from missing frames) that are saved to audio_output.wav; 0 = none");
REXCVAR_DEFINE_INT32(audio_dump_output_from_s, 0, "Audio",
                     "Diagnostic: seconds of SDL output skipped before the dump");
// mk9-lauta (2026-11-22): a player heard no announcer and no fighters' intros in a fight and the voices low: what a
// device that says 5.1 or 7.1 (Windows' speaker setup) with two speakers or headphones behind it does to a game that
// puts its voices in the center channel. "stereo" folds the game's 5.1 to two channels whatever the device says.
// mk9-lauta (2026-11-23): a player's sound cut and then the game hung. See SDLAudioDriver::Watch.
REXCVAR_DEFINE_BOOL(audio_watch_device, true, "Audio",
                    "A device that stops taking the sound for 0.4 s while the game has some for it (unplugged, "
                    "taken, its driver reset) is let go: the sound goes on in time, played nowhere, and the device is "
                    "opened again every 2 s. Off: the game's audio waits for it (and the game with it)");
REXCVAR_DEFINE_BOOL(audio_test_fake_device, false, "Audio",
                    "Diagnostic: a device of the driver's own instead of SDL's, taking the frames in time and playing "
                    "them nowhere (the audio watch's tests on a PC without one); audio_test_stall_s stops it");
REXCVAR_DEFINE_INT32(audio_test_stall_s, 0, "Audio",
                     "Diagnostic: at this second after the start the device's stream is paused, as a device that "
                     "stops taking the sound (0: never)");
REXCVAR_DEFINE_STRING(audio_output, "auto", "Audio",
                      "The sound's channels: auto (as the device says: 5.1 through to a device of more than two "
                      "channels, folded to stereo otherwise) or stereo (always folded to two channels, the center's "
                      "voices in both speakers)");

namespace rex::audio::sdl {

namespace {

// Diagnostic audio_dump_output_s and the silence report: only SDL's audio thread uses them.
struct DumpOutput {
  std::vector<float> samples;
  uint64_t skipped = 0;  // samples per channel skipped before starting
  bool written = false;
};
DumpOutput dump_output;
uint64_t frames_with_data = 0;
uint64_t frames_of_silence = 0;
std::chrono::steady_clock::time_point last_report_output{};

std::atomic<SDLAudioDriver::Background> game_background{SDLAudioDriver::Background::kNo};

void RecordOutput(const float* data, int bytes, uint32_t channels) {
  const int32_t seconds = REXCVAR_GET(audio_dump_output_s);
  if (seconds <= 0 || dump_output.written || !channels || bytes <= 0) {
    return;
  }
  const size_t samples = size_t(bytes) / sizeof(float);
  const uint64_t skip = uint64_t(std::max(REXCVAR_GET(audio_dump_output_from_s), 0)) * 48000;
  if (dump_output.skipped < skip) {
    dump_output.skipped += samples / channels;
    return;
  }
  dump_output.samples.insert(dump_output.samples.end(), data, data + samples);
  if (dump_output.samples.size() < size_t(seconds) * 48000 * channels) {
    return;
  }
  dump_output.written = true;
  const auto path = rex::filesystem::GetExecutableFolder() / "audio_output.wav";
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (file) {
    const uint32_t bytes_data = uint32_t(dump_output.samples.size() * sizeof(float));
    const auto u32 = [&](uint32_t v) { file.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](uint16_t v) { file.write(reinterpret_cast<const char*>(&v), 2); };
    file.write("RIFF", 4);
    u32(36 + bytes_data);
    file.write("WAVEfmt ", 8);
    u32(16);
    u16(3);  // IEEE float
    u16(uint16_t(channels));
    u32(48000);
    u32(48000 * channels * 4);
    u16(uint16_t(channels * 4));
    u16(32);
    file.write("data", 4);
    u32(bytes_data);
    file.write(reinterpret_cast<const char*>(dump_output.samples.data()), bytes_data);
    REXAPU_INFO("[audio] SDL output dump: {} samples per channel, {} channels, in {}",
                dump_output.samples.size() / channels, channels, path.string());
  }
  dump_output.samples = std::vector<float>();
}

// mk9-nx (2026-11-08): the loudest sample the game gave in the report's window (before audio_mute), so a muted test
// run still tells sound from silence. A frame: 6 channels x 256 big-endian floats.
float peak_level = 0;
void MeasureFrame(const float* frame) {
  const uint32_t* words = reinterpret_cast<const uint32_t*>(frame);
  for (int i = 0; i < 6 * 256; i += 7) {  // every 7th sample is enough for a meter
    uint32_t w = words[i];
    w = (w >> 24) | ((w >> 8) & 0xFF00) | ((w << 8) & 0xFF0000) | (w << 24);
    float v;
    std::memcpy(&v, &w, 4);
    v = v < 0 ? -v : v;
    if (v > peak_level && v < 1e6f) peak_level = v;
  }
}

void CountFrame(bool silence) {
  ++(silence ? frames_of_silence : frames_with_data);
  const auto now = std::chrono::steady_clock::now();
  if (now - last_report_output < std::chrono::seconds(10)) {
    return;
  }
  if (last_report_output.time_since_epoch().count() != 0) {
    REXAPU_INFO("[audio] SDL in 10 s: {} frames with data and {} of silence from missing frames; loudest sample {:.3f}",
                frames_with_data, frames_of_silence, peak_level);
  }
  peak_level = 0;
  frames_with_data = 0;
  frames_of_silence = 0;
  last_report_output = now;
}

}  // namespace

SDLAudioDriver::SDLAudioDriver(memory::Memory* memory, rex::thread::Semaphore* semaphore)
    : AudioDriver(memory), semaphore_(semaphore) {}

void SDLAudioDriver::SetBackground(Background background) {
  game_background.store(background, std::memory_order_relaxed);
}

SDLAudioDriver::~SDLAudioDriver() {
  if (watch_.joinable()) {
    active_watch_ = false;
    watch_.join();
  }
  if (fake_.joinable()) {
    active_fake_ = false;
    fake_.join();
  }
  if (no_device_.joinable()) {
    active_no_device_ = false;
    no_device_.join();
  }
  if (pump_.joinable()) {
    active_pump_ = false;
    pump_.join();
  }
  assert_true(frames_queued_.empty());
  assert_true(frames_unused_.empty());
}

bool SDLAudioDriver::Initialize() {
  // Set audio category for proper OS audio handling
  SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");

  // Set app name for audio device identification
  SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, "rexglue");

  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    REXAPU_ERROR("SDL_InitSubSystem(SDL_INIT_AUDIO) failed: {}", SDL_GetError());
  } else {
    sdl_initialized_ = true;
  }
  if (!sdl_initialized_ || !OpenDevice()) {
    REXAPU_WARN("[audio] no audio device: the game's sound is taken in time and played nowhere until there is one "
                "(looked for every 2 s)");
    active_no_device_ = true;
    no_device_ = std::thread([this]() { NoDevice(); });
  }
  if (REXCVAR_GET(audio_watch_device) || REXCVAR_GET(audio_test_stall_s) > 0) {
    active_watch_ = true;
    watch_ = std::thread([this]() { Watch(); });
  }

  if (REXCVAR_GET(audio_sdl_pump)) {
    active_pump_ = true;
    pump_ = std::thread([this]() { Pump(); });
    REXAPU_INFO("audio: diagnostic pump at 187.5 Hz active");
  }

  return true;
}

// mk9-lauta (2026-11-23): the device that stopped taking the sound. The game's audio thread waits for each frame it
// submits to be taken (the callback's release), and the game waits on its audio: a device that no longer calls back
// (headphones or a Bluetooth speaker gone with no other device, the device taken, a driver reset) left the sound cut and
// then the game hung. Every 100 ms: frames waiting and none taken for 0.4 s, the device is let go and the no-device
// thread takes the frames in time (and opens the device again every 2 s).
void SDLAudioDriver::Watch() {
  using Clock = std::chrono::steady_clock;
  const auto start = Clock::now();
  const int32_t stall_s = REXCVAR_GET(audio_test_stall_s);
  bool stalled = false;
  while (active_watch_.load(std::memory_order_relaxed)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto now = Clock::now();
    if (stall_s > 0 && !stalled && now - start >= std::chrono::seconds(stall_s)) {
      stalled = true;
      std::lock_guard<std::mutex> lock(device_mutex_);
      if (active_fake_.load(std::memory_order_relaxed)) {
        fake_stalled_ = true;
        REXAPU_WARN("[audio] audio_test_stall_s: the fake device stopped taking the sound at {} s", stall_s);
      } else if (sdl_stream_ && SDL_PauseAudioStreamDevice(sdl_stream_)) {
        REXAPU_WARN("[audio] audio_test_stall_s: the device's stream paused at {} s", stall_s);
      }
    }
    if (!REXCVAR_GET(audio_watch_device) || active_no_device_.load(std::memory_order_relaxed) ||
        active_pump_.load(std::memory_order_relaxed)) {
      continue;
    }
    // mk9-lauta (2026-12-23): the game out of the screen (SetBackground): it waits, and its device with it (which then
    // has a second to start again), or it goes on, and the device is let go now
    const Background background = game_background.load(std::memory_order_relaxed);
    if (background == Background::kHold) {
      last_taken_ns_.store(
          std::chrono::duration_cast<std::chrono::nanoseconds>((now + std::chrono::seconds(1)).time_since_epoch())
              .count(),
          std::memory_order_relaxed);
      continue;
    }
    const bool nowhere = background == Background::kNowhere;
    size_t waiting = 0;
    {
      std::unique_lock<std::mutex> guard(frames_mutex_);
      waiting = frames_queued_.size();
    }
    const int64_t last = last_taken_ns_.load(std::memory_order_relaxed);
    const int64_t now_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    if (!nowhere &&
        (waiting < 2 || last == 0 || now_ns - last < 400'000'000 || REXCVAR_GET(audio_sdl_burst_frames) > 1)) {
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(device_mutex_);
      if (sdl_stream_) {
        SDL_DestroyAudioStream(sdl_stream_);
        sdl_stream_ = nullptr;
      }
      if (fake_.joinable()) {
        active_fake_ = false;
        fake_.join();
      }
    }
    if (nowhere) {
      REXAPU_INFO("[audio] the game goes on out of the screen: its sound is played nowhere until it is back");
    } else {
      REXAPU_WARN("[audio] the device took no sound for {} ms with {} frames waiting (unplugged, taken or reset): the "
                  "sound goes on played nowhere, and the device is opened again every 2 s",
                  (now_ns - last) / 1'000'000, waiting);
    }
    if (no_device_.joinable()) no_device_.join();
    active_no_device_ = true;
    no_device_ = std::thread([this]() { NoDevice(); });
  }
}

void SDLAudioDriver::NoDevice() {
  using Clock = std::chrono::steady_clock;
  const auto interval = std::chrono::nanoseconds(1'000'000'000ll * channel_samples_ / frame_frequency_);
  auto deadline = Clock::now() + interval;
  auto next_look = Clock::now() + std::chrono::seconds(2);
  while (active_no_device_.load(std::memory_order_relaxed)) {
    const auto now = Clock::now();
    // mk9-lauta (2026-12-23): out of the screen no device is opened; back in it, at once
    const Background background = game_background.load(std::memory_order_relaxed);
    if (background != Background::kNo) next_look = now;
    if (background == Background::kHold) {  // the game waits: its sound too
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      deadline = Clock::now() + interval;
      continue;
    }
    if (background == Background::kNo && now >= next_look) {
      next_look = now + std::chrono::seconds(2);
      // the device's callback takes the frames from the moment it opens; this thread then stops taking them
      bool opened = false;
      if (sdl_initialized_) {
        std::lock_guard<std::mutex> lock(device_mutex_);
        opened = OpenDevice();
      }
      if (opened) {
        REXAPU_INFO("[audio] an audio device is there now: the sound plays on it");
        active_no_device_ = false;
        return;
      }
    }
    if (now < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      continue;
    }
    // each frame's time gone by: a queued frame taken, as the device's callback takes one (with its release);
    // none queued, nothing owed (the callback plays silence then)
    while (deadline <= now) {
      bool taken = false;
      {
        std::unique_lock<std::mutex> guard(frames_mutex_);
        if (!frames_queued_.empty()) {
          frames_unused_.push(frames_queued_.front());
          frames_queued_.pop();
          taken = true;
        }
      }
      if (taken && !active_pump_.load(std::memory_order_relaxed)) {
        semaphore_->Release(1, nullptr);
      }
      deadline += interval;
    }
    if (now - deadline > std::chrono::milliseconds(100)) {  // a long stall: no catching up on it
      deadline = now + interval;
    }
  }
}

// audio_test_fake_device: the frames taken in time, with their releases, as SDL's callback takes them, until the test
// stalls it (a device that stops taking the sound) or the watch lets it go.
void SDLAudioDriver::FakeDevice() {
  using Clock = std::chrono::steady_clock;
  const auto interval = std::chrono::nanoseconds(1'000'000'000ll * channel_samples_ / frame_frequency_);
  auto deadline = Clock::now() + interval;
  while (active_fake_.load(std::memory_order_relaxed)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (fake_stalled_.load(std::memory_order_relaxed)) continue;
    const auto now = Clock::now();
    while (deadline <= now) {
      last_taken_ns_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count(),
                           std::memory_order_relaxed);
      bool taken = false;
      {
        std::unique_lock<std::mutex> guard(frames_mutex_);
        if (!frames_queued_.empty()) {
          float* buffer = frames_queued_.front();
          // mk9-lauta (2026-11-23): audio_dump_output_s with no device too, what a stereo one would have got (the
          // tests' way to hear the game: the select screen's voices were checked so)
          if (REXCVAR_GET(audio_dump_output_s) > 0) {
            std::vector<float> stereo(size_t(channel_samples_) * 2);
            conversion::sequential_6_BE_to_interleaved_2_LE(stereo.data(), buffer, channel_samples_, GetStereoFold(),
                                                            GetOutputGain());
            RecordOutput(stereo.data(), int(stereo.size() * sizeof(float)), 2);
          }
          frames_unused_.push(buffer);
          frames_queued_.pop();
          taken = true;
        }
      }
      if (taken) semaphore_->Release(1, nullptr);
      deadline += interval;
    }
  }
}

bool SDLAudioDriver::OpenDevice() {
  if (REXCVAR_GET(audio_test_fake_device)) {
    if (fake_.joinable()) {
      active_fake_ = false;
      fake_.join();
    }
    fake_stalled_ = false;
    active_fake_ = true;
    last_taken_ns_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count(),
                         std::memory_order_relaxed);
    fake_ = std::thread([this]() { FakeDevice(); });
    REXAPU_INFO("audio endpoint 'audio_test_fake_device': the frames taken in time, played nowhere");
    return true;
  }
  // Tried again every 2 s while there is no device: only the first failure is logged.
  static bool failure_logged = false;
  const auto fail = [&](const char* what) {
    if (!failure_logged) {
      REXAPU_ERROR("{} failed: {}", what, SDL_GetError());
      failure_logged = true;
    }
    if (sdl_stream_) {
      SDL_DestroyAudioStream(sdl_stream_);
      sdl_stream_ = nullptr;
    }
    return false;
  };
  SDL_AudioSpec desired_spec = {};
  SDL_AudioSpec obtained_spec = {};
  desired_spec.freq = frame_frequency_;
  desired_spec.format = SDL_AUDIO_F32LE;
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-22): a phone plays two channels, and takes the game's six all the same: what is left of them is
  // up to its mixer (no voices, or no sound). Two from the start, the center's voices in both.
  const bool two = true;
#else
  const bool two = false;
#endif
  desired_spec.channels = two ? 2 : frame_channels_;
  sdl_device_channels_ = uint8_t(desired_spec.channels);
  sdl_stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired_spec,
                                          SDLCallback, this);
  if (!sdl_stream_) {
    return fail("SDL_OpenAudioDeviceStream()");
  }

  SDL_AudioDeviceID sdl_device = SDL_GetAudioStreamDevice(sdl_stream_);
  if (!sdl_device) {
    return fail("SDL_GetAudioStreamDevice()");
  }

  if (!SDL_GetAudioDeviceFormat(sdl_device, &obtained_spec, NULL)) {
    REXAPU_WARN("SDL_GetAudioDeviceFormat() failed: {}", SDL_GetError());
    obtained_spec = desired_spec;
  }

  // A 1-channel device gets the stereo fold too, then SDL collapses to mono.
  // Handing it a 6ch stream instead would use SDL's own downmix.
  const bool stereo = REXCVAR_GET(audio_output) == "stereo";
  if (!two && (obtained_spec.channels <= 2 || stereo)) {
    SDL_DestroyAudioStream(sdl_stream_);
    sdl_stream_ = nullptr;
    desired_spec.channels = 2;
    sdl_device_channels_ = 2;
    sdl_stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired_spec,
                                            SDLCallback, this);
    if (!sdl_stream_) {
      return fail("SDL_OpenAudioDeviceStream() (stereo fallback)");
    }
    sdl_device = SDL_GetAudioStreamDevice(sdl_stream_);
    if (!sdl_device) {
      return fail("SDL_GetAudioStreamDevice() (stereo fallback)");
    }
  }

  // The endpoint layout decides which mix the callback runs, and it is the
  // first thing worth knowing when a report says the balance is wrong on one
  // speaker setup and right on another.
  const char* device_name = SDL_GetAudioDeviceName(sdl_device);
  REXAPU_INFO("audio endpoint '{}': {} ch, {} Hz, format 0x{:04X}; submitting {} ch{}",
              device_name ? device_name : "?", obtained_spec.channels, obtained_spec.freq,
              static_cast<uint32_t>(obtained_spec.format), static_cast<int>(sdl_device_channels_),
              stereo && obtained_spec.channels > 2 ? " (audio_output = stereo)" : "");

  if (!SDL_ResumeAudioDevice(sdl_device)) {
    return fail("SDL_ResumeAudioDevice()");
  }
  // mk9-lauta (2026-11-23): the watch counts from here until the first callback
  last_taken_ns_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count(),
                       std::memory_order_relaxed);
  return true;
}

void SDLAudioDriver::Pump() {
  using Clock = std::chrono::steady_clock;
  const auto interval =
      std::chrono::nanoseconds(1'000'000'000ll * channel_samples_ / frame_frequency_);
  auto deadline = Clock::now() + interval;
#if defined(__APPLE__)
  // mk9-lauta (2026-12-21): a real-time thread (time-constraint policy, as Core Audio's own threads): woken on time by
  // the scheduler, without the timer leeway macOS gives other threads (a background process's can be many ms, and the
  // game's frames follow this pump), and without a busy wait.
  {
    mach_timebase_info_data_t timebase;
    mach_timebase_info(&timebase);
    const auto to_abs = [&](std::chrono::nanoseconds ns) {
      return uint32_t(double(ns.count()) * timebase.denom / timebase.numer);
    };
    thread_time_constraint_policy_data_t policy;
    policy.period = to_abs(interval);
    policy.computation = to_abs(std::chrono::microseconds(500));
    policy.constraint = to_abs(interval / 2);
    policy.preemptible = TRUE;
    const kern_return_t result =
        thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    if (result != KERN_SUCCESS)
      REXAPU_WARN("SDLAudioDriver: the pump thread's real-time policy failed ({})", int(result));
  }
#endif
  while (active_pump_.load(std::memory_order_relaxed)) {
    const auto now = Clock::now();
    if (now < deadline) {
#if defined(__APPLE__)
      // mk9-lauta (2026-12-21): macOS sleeps. The yield loop kept a whole core busy, which on a Mac's efficiency cores
      // (a slow Mac) took a core from the game and render threads. rex::thread::Sleep is a kqueue timer exempt from
      // timer coalescing (the real-time policy is not kept for a background process, whose plain sleeps macOS fires
      // up to 100 ms late).
      rex::thread::Sleep(std::chrono::duration_cast<std::chrono::microseconds>(deadline - now));
#else
      std::this_thread::yield();  // no sleep: on Windows it can overshoot by several ms
#endif
      continue;
    }
    size_t in_queue;
    {
      std::unique_lock<std::mutex> guard(frames_mutex_);
      in_queue = frames_queued_.size();
    }
    if (in_queue <= pump_target_.load(std::memory_order_relaxed)) {
      semaphore_->Release(1, nullptr);
    }
    if (in_queue < 2) {
      semaphore_->Release(1, nullptr);
    }
    deadline += interval;
    if (now >= deadline) {
      deadline = now + interval;
    }
  }
}

void SDLAudioDriver::SubmitFrame(uint32_t frame_ptr) {
  const auto input_frame = memory_->TranslateVirtual<float*>(frame_ptr);
  float* output_frame;
  {
    std::unique_lock<std::mutex> guard(frames_mutex_);
    if (frames_unused_.empty()) {
      output_frame = new float[frame_samples_];
    } else {
      output_frame = frames_unused_.top();
      frames_unused_.pop();
    }
  }

  std::memcpy(output_frame, input_frame, frame_samples_ * sizeof(float));

  static uint32_t sdl_submit_count = 0;
  if (sdl_submit_count < 10) {
    REXAPU_DEBUG("SDLAudioDriver::SubmitFrame: frame_ptr={:08X} queued_count={}", frame_ptr,
                 frames_queued_.size() + 1);
    sdl_submit_count++;
  }

  {
    std::unique_lock<std::mutex> guard(frames_mutex_);
    frames_queued_.push(output_frame);
    PROFILE_BUFFER_QUEUE_DEPTH(static_cast<int64_t>(frames_queued_.size()));
  }
}

void SDLAudioDriver::Shutdown() {
  if (watch_.joinable()) {
    active_watch_ = false;
    watch_.join();
  }
  if (fake_.joinable()) {
    active_fake_ = false;
    fake_.join();
  }
  if (no_device_.joinable()) {
    active_no_device_ = false;
    no_device_.join();
  }
  if (pump_.joinable()) {
    active_pump_ = false;
    pump_.join();
  }
  if (sdl_stream_) {
    SDL_DestroyAudioStream(sdl_stream_);
    sdl_stream_ = nullptr;
  }
  if (sdl_initialized_) {
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    sdl_initialized_ = false;
  }
  std::unique_lock<std::mutex> guard(frames_mutex_);
  while (!frames_unused_.empty()) {
    delete[] frames_unused_.top();
    frames_unused_.pop();
  }
  while (!frames_queued_.empty()) {
    delete[] frames_queued_.front();
    frames_queued_.pop();
  }
}

void SDLAudioDriver::SDLCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                                 [[maybe_unused]] int total_amount) {
  SCOPE_profile_cpu_f("apu");
  if (!userdata || !stream) {
    REXAPU_ERROR("SDLAudioDriver::SDLCallback called with nullptr.");
    return;
  }
  const auto driver = static_cast<SDLAudioDriver*>(userdata);
  // mk9-lauta (2026-11-23): for the watch (Watch): the device calls back, it is alive
  driver->last_taken_ns_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count(),
                               std::memory_order_relaxed);
  const int sample_count =
      static_cast<int>(channel_samples_ * std::max<uint8_t>(driver->sdl_device_channels_, 1));
  const int len = static_cast<int>(sizeof(float) * sample_count);
  float* data = SDL_stack_alloc(float, sample_count);
  if (!data) {
    REXAPU_ERROR("SDLAudioDriver::SDLCallback failed to allocate {} samples", sample_count);
    return;
  }
  // Snapshot once. A change mid-callback would split the frame across two mixes.
  const StereoFold fold = GetStereoFold();
  const SurroundMix mix = GetSurroundMix();
  const float gain = GetOutputGain();
  const int32_t burst = REXCVAR_GET(audio_sdl_burst_frames);
  if (burst > 1) {
    // Diagnostic: up to N frames at once, each with its release, into a private buffer SDL feeds from.
    // The game then gets the calls in bursts, as on the Switch.
    while (additional_amount > 0) {
      if (driver->read_burst_ >= driver->burst_.size()) {
        driver->burst_.clear();
        driver->read_burst_ = 0;
        std::unique_lock<std::mutex> guard(driver->frames_mutex_);
        for (int32_t k = 0; k < burst && !driver->frames_queued_.empty(); ++k) {
          float* buffer = driver->frames_queued_.front();
          driver->frames_queued_.pop();
          MeasureFrame(buffer);
          const size_t start = driver->burst_.size();
          driver->burst_.resize(start + size_t(sample_count));
          if (REXCVAR_GET(audio_mute)) {
            std::fill(driver->burst_.begin() + start, driver->burst_.end(), 0.0f);
          } else if (driver->sdl_device_channels_ == 2) {
            conversion::sequential_6_BE_to_interleaved_2_LE(driver->burst_.data() + start, buffer,
                                                            channel_samples_, fold, gain);
          } else {
            conversion::sequential_6_BE_to_interleaved_6_LE(driver->burst_.data() + start, buffer,
                                                            channel_samples_, mix, gain);
          }
          driver->frames_unused_.push(buffer);
          if (!driver->active_pump_.load(std::memory_order_relaxed)) {
            auto ret = driver->semaphore_->Release(1, nullptr);
            assert_true(ret);
          }
        }
      }
      if (driver->read_burst_ >= driver->burst_.size()) {
        // Nothing queued: silence without a release, as in the normal path.
        std::memset(data, 0, len);
        if (!SDL_PutAudioStreamData(stream, data, len)) {
          break;
        }
        RecordOutput(data, len, driver->sdl_device_channels_);
        CountFrame(true);
        additional_amount -= len;
        continue;
      }
      if (!SDL_PutAudioStreamData(stream, driver->burst_.data() + driver->read_burst_, len)) {
        break;
      }
      RecordOutput(driver->burst_.data() + driver->read_burst_, len, driver->sdl_device_channels_);
      CountFrame(false);
      driver->read_burst_ += size_t(sample_count);
      additional_amount -= len;
    }
    SDL_stack_free(data);
    return;
  }
  while (additional_amount > 0) {
    static uint32_t sdl_callback_count = 0;
    std::unique_lock<std::mutex> guard(driver->frames_mutex_);
    if (driver->frames_queued_.empty()) {
      if (sdl_callback_count < 10) {
        REXAPU_DEBUG("SDLCallback: no frames queued (silence)");
        sdl_callback_count++;
      }
      if (driver->active_pump_.load(std::memory_order_relaxed)) {
        const uint32_t target = driver->pump_target_.load(std::memory_order_relaxed);
        if (target < 12) {
          driver->pump_target_.store(target + 1, std::memory_order_relaxed);
          REXAPU_INFO("[audio] a frame missing: the pump keeps {} frames queued now", target + 1);
        }
      }
      std::memset(data, 0, len);
      if (!SDL_PutAudioStreamData(stream, data, len)) {
        REXAPU_ERROR("SDL_PutAudioStreamData() failed while filling silence: {}", SDL_GetError());
        break;
      }
      RecordOutput(data, len, driver->sdl_device_channels_);
      CountFrame(true);
      additional_amount -= len;
    } else {
      auto buffer = driver->frames_queued_.front();
      driver->frames_queued_.pop();
      MeasureFrame(buffer);
      if (REXCVAR_GET(audio_mute)) {
        std::memset(data, 0, len);
      } else {
        switch (driver->sdl_device_channels_) {
          case 2:
            conversion::sequential_6_BE_to_interleaved_2_LE(data, buffer, channel_samples_, fold,
                                                            gain);
            break;
          case 6:
            conversion::sequential_6_BE_to_interleaved_6_LE(data, buffer, channel_samples_, mix,
                                                            gain);
            break;
          default:
            assert_unhandled_case(driver->sdl_device_channels_);
            break;
        }
      }
      if (!SDL_PutAudioStreamData(stream, data, len)) {
        REXAPU_ERROR("SDL_PutAudioStreamData() failed: {}", SDL_GetError());
        driver->frames_unused_.push(buffer);
        break;
      }
      RecordOutput(data, len, driver->sdl_device_channels_);
      CountFrame(false);
      driver->frames_unused_.push(buffer);

      if (!driver->active_pump_.load(std::memory_order_relaxed)) {
        auto ret = driver->semaphore_->Release(1, nullptr);
        assert_true(ret);
      }
      additional_amount -= len;
    }
  }
  SDL_stack_free(data);
}

}  // namespace rex::audio::sdl
