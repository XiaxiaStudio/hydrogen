/* Minimal ALSA prototypes for the Hydrogen gfx ALSA backend (alsa.hydro).
 *
 * The ALSA development headers are not required: Hydrogen's FFI scanner reads
 * this file to validate prototypes and infer argument/return widths (see
 * docs/GAME_DEV.md, "Audio").  Pointers are written as `void *` so H passes
 * them as Int handles; in particular `snd_pcm_writei` receives the address of
 * a malloc'd C buffer (alsa.hydro fills it byte-by-byte with memset, avoiding H
 * String allocations per write).
 *
 * Real ALSA signatures (asoundlib.h):
 *   int snd_pcm_open(snd_pcm_t **pcmp, const char *name,
 *                    snd_pcm_stream_t stream, int mode);
 *   int snd_pcm_set_params(snd_pcm_t *pcm, snd_pcm_format_t format,
 *                          snd_pcm_access_t access, unsigned int channels,
 *                          unsigned int rate, int soft_resample,
 *                          unsigned int latency);
 *   snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t *pcm, const void *buffer,
 *                                    snd_pcm_uframes_t size);  (buffer is passed
 *   as an Int pointer to malloc'd S16_LE bytes)
 *   int snd_pcm_recover(snd_pcm_t *pcm, int err, int silent);
 *   int snd_pcm_drain(snd_pcm_t *pcm);
 *   int snd_pcm_close(snd_pcm_t *pcm);
 *   const char *snd_strerror(int errnum);
 *
 * `snd_pcm_set_params` takes 7 arguments (within the ARM64 C FFI limit of 8).
 * `snd_pcm_open` writes the `snd_pcm_t *` handle through the first argument,
 * so alsa.hydro passes the address of a malloc'd 8-byte slot and reads the
 * pointer back byte-by-byte (little-endian Linux).
 */
int snd_pcm_open(void *ppcm, const char *name, int stream, int mode);
int snd_pcm_set_params(void *pcm, int format, int access, unsigned int channels, unsigned int rate, int soft_resample, unsigned int latency);
long snd_pcm_writei(void *pcm, void *buffer, unsigned long size);
int snd_pcm_recover(void *pcm, int err, int silent);
int snd_pcm_drain(void *pcm);
int snd_pcm_close(void *pcm);
const char *snd_strerror(int errnum);
