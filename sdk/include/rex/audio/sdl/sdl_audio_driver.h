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

#pragma once

#include <atomic>
#include <mutex>
#include <queue>
#include <stack>
#include <thread>
#include <vector>

#include <rex/audio/audio_driver.h>
#include <rex/thread.h>

#include <SDL3/SDL.h>

namespace rex::audio::sdl {

class SDLAudioDriver : public AudioDriver {
 public:
  SDLAudioDriver(memory::Memory* memory, rex::thread::Semaphore* semaphore);
  ~SDLAudioDriver() override;

  bool Initialize();
  void SubmitFrame(uint32_t frame_ptr) override;
  void Shutdown();

  // mk9-lauta (2026-12-23, Android): the game out of the screen. SDL pauses the device then, which the watch took for
  // one that went away: it opened another, and the game was heard over whatever the player had gone to. kHold: the game
  // waits as well, and no sound is taken until it is back; kNowhere: the game goes on (an online fight), its sound taken
  // in time and played nowhere. Any thread; every driver there is.
  enum class Background { kNo, kHold, kNowhere };
  static void SetBackground(Background background);

 protected:
  static void SDLCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                          int total_amount);

  rex::thread::Semaphore* semaphore_ = nullptr;

  SDL_AudioStream* sdl_stream_ = nullptr;
  bool sdl_initialized_ = false;
  uint8_t sdl_device_channels_ = 0;

  static const uint32_t frame_frequency_ = 48000;
  static const uint32_t frame_channels_ = 6;
  static const uint32_t channel_samples_ = 256;
  static const uint32_t frame_samples_ = frame_channels_ * channel_samples_;
  static const uint32_t frame_size_ = sizeof(float) * frame_samples_;
  std::queue<float*> frames_queued_ = {};
  std::stack<float*> frames_unused_ = {};
  std::mutex frames_mutex_ = {};
  // Diagnostic audio_sdl_burst_frames: already converted samples from the last burst still to be
  // delivered to SDL. Only SDL's audio thread uses them.
  std::vector<float> burst_ = {};
  size_t read_burst_ = 0;
  // Diagnostic audio_sdl_pump: a thread that requests a frame every 5.333 ms while the queue holds at
  // most 6, like the Switch driver's pump; with it, SDL does not release the semaphore when consuming.
  void Pump();
  std::thread pump_ = {};
  std::atomic<bool> active_pump_{false};
  // mk9-lauta (2026-12-21): frames the pump keeps queued (6 = 32 ms); one more after each frame SDL found missing, up to
  // 12 (a slow Mac's audio thread late at times: the cushion grows instead of each miss being a pop).
  std::atomic<uint32_t> pump_target_{6};
  // mk9-nx (2026-11-22): no audio device when the game starts (a monitor's speakers off, nothing plugged in). The
  // game's audio thread waits for each frame to be taken, so a driver that is not there hangs it (the intro's movie
  // never ends). Without a device, a thread takes the frames in time and plays them nowhere, and opens the device
  // when one appears (looked for every 2 s).
  bool OpenDevice();
  void NoDevice();
  std::thread no_device_ = {};
  std::atomic<bool> active_no_device_{false};
  // mk9-lauta (2026-11-23): a device that stops taking the sound is let go (audio_watch_device): the time the callback
  // last took a frame, and the thread that watches it. device_mutex_ keeps the stream's opening and letting go apart.
  void Watch();
  std::thread watch_ = {};
  std::atomic<bool> active_watch_{false};
  std::atomic<int64_t> last_taken_ns_{0};
  std::mutex device_mutex_ = {};
  // audio_test_fake_device (tests): a device of the driver's own
  void FakeDevice();
  std::thread fake_ = {};
  std::atomic<bool> active_fake_{false};
  std::atomic<bool> fake_stalled_{false};
};

}  // namespace rex::audio::sdl
