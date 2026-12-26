/**
 * @file    gpu/render/gpu_self_test.h
 * @brief   The GPU tried with everything the game draws with, without the game's files.
 *
 * mk9-lauta (2026-12-25): what a phone's driver does with this renderer is only known by running it there, and the phones
 * are the players' or rented ones, where the game's files may not be. The translated shaders and the list of the game's
 * pipelines are in the app already, so each listed pipeline is made and draws made-up triangles, with made-up constants
 * and textures, into a tile of a picture, which is compared with what a PC's GPU drew there (gpu_test_reference.bin, made
 * by the same code). The report (logs/gpu_test_<date>.txt, and the picture beside it) says which pipelines the driver does
 * not make, which end the process or lose the device, which draw something else, and how long all of it takes.
 *
 * A driver that ends the process is one of the results: what was found so far is in a file this process shares, and the
 * next start goes on from there, one pipeline at a time where it died.
 *
 * mk9_gpu_test: "run" (a message at the end), "auto" (none: rented phones, the emulator) or "reference" (a PC writes the
 * file the others are compared with). tools/android/gpu_test runs it and reads what comes out.
 */
#pragma once

namespace renut::gpu {

// Whether this start is for the test.
bool SelfTestAsked();
// The test: opens a window of its own and ends the process. Before the game's window and its files (Mk9App).
[[noreturn]] void RunSelfTest();

} // namespace renut::gpu
