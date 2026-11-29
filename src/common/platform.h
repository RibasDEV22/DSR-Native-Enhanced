#pragma once
#include <cstdint>
#include <string>
// Small hooks the platform layer provides to the runtime.

namespace dsr::platform {
// True if the core (dsrcore) was compiled with optimisation.
bool NativeCodeOptimized();

// Creates a new file the user can reach (Android: Download/DSRNative/logs/<name> via MediaStore) and returns
// a writable fd, or -1. Safe to call from any thread.
using CreateUserFileFn = int (*)(const char* name, const char* mime_type);
void SetCreateUserFile(CreateUserFileFn fn);
int CreateUserFile(const char* name, const char* mime_type);

// Asks the player for a line of text (the game's software keyboard). Asynchronous: the result is
// delivered with DeliverText and collected with TakeText. Returns false if no text input is available.
using RequestTextFn = bool (*)(const char* title, const std::u16string& initial, int max_length);
void SetRequestText(RequestTextFn fn);
bool RequestText(const char* title, const std::u16string& initial, int max_length);
void DeliverText(bool ok, const std::u16string& text);
// True once a result is available (then fills ok/text and clears it).
bool TakeText(bool* ok, std::u16string* text);

// Shows a short message on screen (Android: a toast). Any thread; no-op where nothing is registered.
using ShowNoticeFn = void (*)(const char* text);
void SetShowNotice(ShowNoticeFn fn);
void ShowNotice(const char* text);

// Keeps the calling thread on the performance cores (off the slowest cluster, where the scheduler puts
// threads that sleep between bursts of work every frame). Once per thread; logs `who`. No-op elsewhere.
// On chips with fewer than 4 fast cores only `essential` threads (the game's main thread) are pinned; the others
// are given all CPUs (dropping a pin inherited from the thread that created them).
void PreferFastCores(const char* who, bool essential = false);
// Lets the calling thread run on every CPU (background workers created by pinned threads inherit their pin).
void UseAllCores();
// On chips with fewer than 4 fast cores: drops a fast-core pin inherited from the creating thread (game threads).
void ReleaseInheritedPin();

// The app is in the background (Android: between onPause and onResume): the game is held still. Presents,
// the audio output and the game's sleeping threads wait in WaitWhilePaused until it comes back.
// Frames shown on screen so far (counted at each present): read by the FPS counter overlay.
void CountFrameShown();
void EnableFrameHistory(bool on);
int Benchmark(bool start, int* result);
void SetOutputSize(unsigned width, unsigned height);
uint32_t OutputSize();
// GPU and render thread CPU microseconds, followed by frame intervals from oldest to newest.
int ReadFrameHistory(int* out, int capacity);
uint64_t FramesShown();

void SetPaused(bool paused);
bool IsPaused();
// Blocks while paused; returns the milliseconds waited (0 if not paused). `grace_ms`: only block once the
// pause has lasted that long (threads mid-way through something short, like writing the save, finish it).
double WaitWhilePaused(int grace_ms = 0);

}  // namespace dsr::platform
