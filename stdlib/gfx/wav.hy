// WAV (RIFF/WAVE) PCM16 decoder for the Hydrogen gfx library.
//
// Supported: PCM (audio format 1), 16-bit signed little-endian, mono or
// stereo, 8000..192000 Hz (44.1 kHz and 48 kHz are the usual choices), with
// arbitrary ancillary chunks before/between fmt and data.  Samples are
// returned interleaved (L, R, L, R, ...) as signed 16-bit Ints.
// Rejected with Result::Err: bad RIFF/WAVE magic, truncated headers or data,
// unsupported formats (non-PCM, 8/24/32-bit), invalid channel counts, chunk
// sizes that overflow the file.
import "bytes.hy"

struct Wav {
    sample_rate: Int,
    channels: Int,
    bits: Int,
    samples: Array<Int>,
}

// Number of sample frames (samples / channels).
fn gfx_wav_frames(w: Wav) -> Int {
    w.samples.len() / w.channels
}

// Convert the interleaved PCM16 samples to Float values in -1.0 .. 1.0.
fn gfx_wav_to_floats(w: Wav) -> Array<Float> {
    var out: Array<Float> = []
    for s in w.samples {
        out.push(float(s) / 32768.0)
    }
    out
}

const GFX_MAX_WAV_DATA: Int = 67108864

// Decode a PCM16 WAV file from its bytes.
fn gfx_wav_decode(data: String) -> Result<Wav, String> {
    let len = data.len()
    if len < 12 {
        return Result::Err("wav: truncated file (need at least 12 bytes)")
    }
    if data.slice(0, 4) != "RIFF" {
        return Result::Err("wav: bad RIFF signature (not a WAV file)")
    }
    if data.slice(8, 12) != "WAVE" {
        return Result::Err("wav: bad WAVE signature (not a WAV file)")
    }
    var have_fmt = false
    var have_data = false
    var audio_format = 0
    var channels = 0
    var sample_rate = 0
    var byte_rate = 0
    var block_align = 0
    var bits = 0
    var data_start = 0
    var data_len = 0
    var pos = 12
    while pos + 8 <= len {
        let cid = data.slice(pos, pos + 4)
        let csize = gfx_byte_value(data[pos + 4]) | (gfx_byte_value(data[pos + 5]) << 8) |
            (gfx_byte_value(data[pos + 6]) << 16) | (gfx_byte_value(data[pos + 7]) << 24)
        if csize < 0 {
            return Result::Err("wav: invalid chunk size in '" + cid + "'")
        }
        let body = pos + 8
        if body + csize > len {
            return Result::Err("wav: truncated '" + cid + "' chunk")
        }
        if cid == "fmt " {
            if csize < 16 {
                return Result::Err("wav: fmt chunk too small (" + str(csize) + " bytes)")
            }
            audio_format = gfx_byte_value(data[body]) | (gfx_byte_value(data[body + 1]) << 8)
            channels = gfx_byte_value(data[body + 2]) | (gfx_byte_value(data[body + 3]) << 8)
            sample_rate = gfx_byte_value(data[body + 4]) | (gfx_byte_value(data[body + 5]) << 8) |
                (gfx_byte_value(data[body + 6]) << 16) | (gfx_byte_value(data[body + 7]) << 24)
            byte_rate = gfx_byte_value(data[body + 8]) | (gfx_byte_value(data[body + 9]) << 8) |
                (gfx_byte_value(data[body + 10]) << 16) | (gfx_byte_value(data[body + 11]) << 24)
            block_align = gfx_byte_value(data[body + 12]) | (gfx_byte_value(data[body + 13]) << 8)
            bits = gfx_byte_value(data[body + 14]) | (gfx_byte_value(data[body + 15]) << 8)
            have_fmt = true
        } else if cid == "data" {
            if have_data {
                return Result::Err("wav: multiple data chunks are not supported")
            }
            data_start = body
            data_len = csize
            have_data = true
        }
        // Chunks are word-aligned; a pad byte follows odd-sized chunks.
        var next = body + csize
        if csize % 2 == 1 && next < len {
            next += 1
        }
        pos = next
    }
    if !have_fmt {
        return Result::Err("wav: missing fmt chunk")
    }
    if !have_data {
        return Result::Err("wav: missing data chunk")
    }
    if audio_format != 1 {
        return Result::Err("wav: unsupported audio format " + str(audio_format) +
            " (PCM format 1 required)")
    }
    if channels != 1 && channels != 2 {
        return Result::Err("wav: unsupported channel count " + str(channels) +
            " (mono or stereo only)")
    }
    if bits != 16 {
        return Result::Err("wav: unsupported bits per sample " + str(bits) + " (16-bit PCM only)")
    }
    if sample_rate < 8000 || sample_rate > 192000 {
        return Result::Err("wav: unsupported sample rate " + str(sample_rate))
    }
    let expected_align = channels * 2
    if block_align != expected_align {
        return Result::Err("wav: invalid block alignment " + str(block_align) + " (expected " +
            str(expected_align) + ")")
    }
    if byte_rate != sample_rate * expected_align {
        return Result::Err("wav: invalid byte rate " + str(byte_rate) + " (expected " +
            str(sample_rate * expected_align) + ")")
    }
    if data_len % expected_align != 0 {
        return Result::Err("wav: data size " + str(data_len) +
            " is not a multiple of the frame size " + str(expected_align))
    }
    if data_len > GFX_MAX_WAV_DATA {
        return Result::Err("wav: data chunk too large (limit " + str(GFX_MAX_WAV_DATA) + " bytes)")
    }
    var samples: Array<Int> = []
    let count = data_len / 2
    var i = 0
    while i < count {
        let lo = gfx_byte_value(data[data_start + i * 2])
        let hi = gfx_byte_value(data[data_start + i * 2 + 1])
        var v = lo | (hi << 8)
        if v >= 32768 {
            // NOTE: keep the constant in a local; `v - 65536` with a literal
            // >= 4096 triggers a current ARM64 codegen bug (reported; see GAME_DEV.md).
            let wrap: Int = 65536
            v = v - wrap
        }
        samples.push(v)
        i += 1
    }
    Result::Ok(Wav { sample_rate: sample_rate, channels: channels, bits: 16, samples: samples })
}
