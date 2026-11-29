# Snapserver Notes For ESP32 Audio Client

This branch's **Snapclient mode** plays a **FLAC** or **Opus** Snapserver stream on an **ESP32-WROVER-IE-N16R8** target. The decoder is chosen per stream from the codec header Snapserver sends, so switching the server needs no reflash. The serial log shows which one is in use:

```text
[snapclient] codec=flac decoder=FLACDecoderFoxen
```

## FLAC or Opus?

| | FLAC | Opus |
| --- | --- | --- |
| Quality | Lossless (no second lossy stage after Spotify) | Lossy re-encode |
| Wi-Fi bandwidth | ~0.7-1 Mbit/s | ~0.2 Mbit/s |
| ESP32 core-1 load (2026-11-28, TPA3126 board) | 58 % busy, 42 % idle | 86 % busy, 14 % idle |
| Device sample rate | 44.1 kHz (as the source) | 48 kHz (Opus has no 44.1 kHz) |

FLAC is the default recommendation when the speaker has a decent Wi-Fi signal.
Opus is the fallback for weak links. PCM (`codec=pcm`, ~1.4 Mbit/s) needs a very
strong signal and is not recommended.

FLAC example:

```ini
[stream]
buffer = 2000
source = pipe:///tmp/snapfifo_spotify?name=Spotify&sampleformat=44100:16:2&codec=flac&chunk_ms=20
```

## Recommended stream profile

Use these settings for the stream this client connects to:

- codec: `flac` (or `opus` for weak Wi-Fi)
- sample format: `44100:16:2`

That means the source FIFO is:

- 44100 Hz
- 16-bit samples
- 2 channels

With FLAC the ESP32 plays 44.1 kHz end to end. With Opus, Snapserver resamples to 48 kHz and the ESP32 decodes Opus to 48 kHz PCM for I2S output (next section).

## Opus sample rate: why 44.1 kHz in but 48 kHz out

Opus only supports 48/24/16/12/8 kHz - it has no 44.1 kHz mode. So the `44100` in
the profile above is just the **source FIFO** rate (what librespot/Spotify feeds
in). Snapserver resamples that up to 48 kHz before Opus encoding, which it logs as:

```text
Resampling input from 44100:16:2 to 48000:16:2 as required by Opus
```

So the full chain is:

```text
Spotify / librespot (44.1 kHz)
  -> Snapserver resample to 48 kHz
  -> Opus encode @ 48 kHz
  -> Wi-Fi
  -> ESP32 Opus decode
  -> 48 kHz PCM
  -> I2S DAC
```

The ESP32 therefore always plays at **48 kHz** in Opus mode. You can confirm it in
the device serial log:

```text
[snapclient-pcm] format=48000 Hz, 16-bit, 2 ch
[i2s] format update=48000 Hz, 16-bit, 2 ch
```

Note: earlier PCM-transport builds ran the client at 44.1 kHz end to end. Moving to
Opus changed the on-device rate to 48 kHz - the 44.1 kHz now lives only on the
server's input side.

## Example Opus `snapserver.conf` source line

```ini
[stream]
buffer = 2000
source = pipe:///tmp/snapfifo_spotify?name=Spotify&sampleformat=44100:16:2&codec=opus&chunk_ms=20
```

### About `buffer`

`buffer` (end-to-end latency, in ms) is the **master jitter cushion** for the
whole system. The ESP32's compressed queue only ever holds about this much audio
in steady state, so a generous value here does more for dropout resistance than
any client-side tuning. `2000` ms is a good starting point for music over Wi-Fi;
raise it if you still see dropouts at weaker signal, lower it only if you need
tighter sync. It does not affect Bluetooth mode.

## Why Opus was used first

- the shared ESP32 I2S/DAC path has already been validated through Bluetooth mode
- PCM transport is too bandwidth-heavy for anything but a very strong ESP32 Wi-Fi signal
- Opus transport should reduce Wi-Fi bandwidth substantially
- this is a test branch intended to validate whether compressed transport is stable enough before replacing the PCM release line

## After changing Snapserver

Restart the server so the new stream settings are applied.

Typical Linux service command:

```bash
sudo systemctl restart snapserver
```

## What to watch for

- Opus decode is the heaviest job on the ESP32 (about two thirds of core 1); FLAC is much lighter
- Wi-Fi quality matters more with FLAC; switch back to Opus if you hear dropouts at weak signal
- both codecs expect a `44100:16:2` FIFO input profile
- the ESP32's compressed queue is 512 KB in PSRAM; output starts once 2 s of audio is queued and refills below 0.25 s (measured in chunks, so it is the same for FLAC and Opus). `dsp load` shows the queue depth, I2S underruns and refills

## Bring-up recommendations

- keep the Snapserver on wired Ethernet if possible
- start with a strong 2.4 GHz Wi-Fi signal at the ESP32
- validate Snapclient mode before adding extra hardware changes around the DAC
