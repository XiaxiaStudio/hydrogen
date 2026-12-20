// ALSA FFI declarations for the ALSA PCM backend (alsa.hy).
//
// Platform-gated by its ".linux.hy" suffix: bound only on Linux targets; on
// x86_64-windows the declarations become zero-returning H stubs (WinMM is the
// Windows audio backend, see winmm.hy / backend.hy).
//
// Linked with: --include stdlib/gfx/alsa_min.h --link asound
// --- ALSA (prototypes in alsa_min.h) ---------------------------------------
extern "C" fn snd_pcm_open(ppcm: Int, name: String, stream: Int, mode: Int) -> Int;
extern "C" fn snd_pcm_set_params(
    pcm: Int, format: Int, access: Int, channels: Int, rate: Int, soft_resample: Int, latency: Int,
) -> Int;
extern "C" fn snd_pcm_writei(pcm: Int, buffer: Int, size: Int) -> Int;
extern "C" fn snd_pcm_recover(pcm: Int, err: Int, silent: Int) -> Int;
extern "C" fn snd_pcm_drain(pcm: Int) -> Int;
extern "C" fn snd_pcm_close(pcm: Int) -> Int;
extern "C" fn snd_strerror(errnum: Int) -> String;
