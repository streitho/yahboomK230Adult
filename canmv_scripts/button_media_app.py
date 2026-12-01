"""
yahboomK230Adult — Top-Right KEY (GPIO 61) Camera + Offline TTS + Hardware MP4/Audio Recorder.

Hardware mapping (Yahboom K230):
  - Top-Left button: Hardware RST (SoC reset, not GPIO)
  - Top-Right button (`KEY` / `YbKey`): GPIO 61 (active LOW, internal pull-up)
  - Speaker enable (`YbSpeaker`): GPIO 48 (active HIGH)
  - Camera: GC2093 MIPI-CSI2 (Sensor id=2)
  - Display: ST7701 640x480 MIPI-DSI

Controls:
  - Top-Right KEY SHORT PRESS (< 700 ms):
      Capture JPEG photo -> /sdcard/captures/pic_XXXX.jpg + HUD confirmation + shutter chime.
  - Top-Right KEY LONG PRESS (>= 700 ms):
      1. Speaks Text-to-Speech (custom /sdcard/tts.txt or status phrase) via YbSpeaker + PyAudio.
      2. Starts hardware H.264 + G.711u MP4 recording (/sdcard/recordings/rec_XXXX.mp4)
         plus standalone 16 kHz WAV audio (/sdcard/recordings/rec_XXXX.wav).
      3. Press Top-Right KEY again to stop, finalize MP4 + WAV on SD card, and speak confirmation.
"""
import gc
import math
import os
import struct
import time

try:
    import image
    from machine import FPIOA, Pin
    from media.display import Display
    from media.media import MediaManager
    from media.mp4format import Mp4CfgStr, Mp4Container
    from media.pyaudio import PyAudio, paInt16
    from media.sensor import Sensor
    ON_K230 = True
except ImportError:
    ON_K230 = False

DISPLAY_W = 640
DISPLAY_H = 480
RECORD_W = 1280
RECORD_H = 720
LONG_PRESS_MS = 700
CAPTURES_DIR = "/sdcard/captures"
RECORDINGS_DIR = "/sdcard/recordings"
TTS_TEXT_FILE = "/sdcard/tts.txt"
SAMPLE_RATE = 16000


def ensure_dir(path):
    try:
        os.mkdir(path)
    except OSError:
        pass


def next_numbered_path(directory, prefix, ext):
    ensure_dir(directory)
    idx = 1
    try:
        for fn in os.listdir(directory):
            if fn.startswith(prefix) and fn.endswith(ext):
                mid = fn[len(prefix) : -len(ext)]
                try:
                    n = int(mid)
                    if n >= idx:
                        idx = n + 1
                except ValueError:
                    pass
    except OSError:
        pass
    return f"{directory}/{prefix}{idx:04d}{ext}"


class TopRightKeyButton:
    """Debounced short/long-press detector for Yahboom K230 Top-Right KEY button (GPIO 61)."""

    def __init__(self, pin_num=61, long_ms=LONG_PRESS_MS):
        self.long_ms = long_ms
        self._down_ms = None
        self._long_fired = False
        if ON_K230:
            fpioa = FPIOA()
            fpioa.set_function(pin_num, FPIOA.GPIO0 + pin_num, ie=1, oe=0)
            self._pin = Pin(pin_num, Pin.IN, pull=Pin.PULL_UP, drive=7)
        else:
            self._pin = None

    def is_pressed(self):
        return (self._pin.value() == 0) if self._pin is not None else False

    def poll(self):
        """Returns 'short', 'long', or None."""
        now = time.ticks_ms() if hasattr(time, "ticks_ms") else int(time.monotonic() * 1000)
        pressed = self.is_pressed()
        if pressed:
            if self._down_ms is None:
                self._down_ms = now
                self._long_fired = False
            elif not self._long_fired:
                held = time.ticks_diff(now, self._down_ms) if hasattr(time, "ticks_diff") else (now - self._down_ms)
                if held >= self.long_ms:
                    self._long_fired = True
                    return "long"
        else:
            if self._down_ms is not None:
                was_long = self._long_fired
                held = time.ticks_diff(now, self._down_ms) if hasattr(time, "ticks_diff") else (now - self._down_ms)
                self._down_ms = None
                self._long_fired = False
                if not was_long and held >= 35:
                    return "short"
        return None


class K230SpeakerTTS:
    """
    Speaker amplifier (GPIO 48) + Offline Formant Text-to-Speech & WAV player.
    Checks /sdcard/audio/tts_<slug>.wav first, falls back to offline formant synthesis.
    """

    # Approximate vowel/consonant formant frequencies (f1, f2, duration_ms, voiced)
    _PHONEMES = {
        "a": (730, 1090, 75, True),
        "e": (530, 1840, 70, True),
        "i": (270, 2290, 70, True),
        "o": (570, 840, 75, True),
        "u": (300, 870, 75, True),
        "r": (490, 1350, 55, True),
        "l": (360, 1050, 55, True),
        "m": (280, 900, 55, True),
        "n": (280, 1450, 55, True),
        "s": (0, 3800, 50, False),
        "t": (0, 3000, 35, False),
        "k": (0, 2200, 35, False),
        "p": (0, 1500, 35, False),
        "d": (320, 1700, 40, True),
        "g": (300, 1500, 40, True),
        "v": (260, 1300, 45, True),
        " ": (0, 0, 70, False),
    }

    def __init__(self, speaker_pin=48):
        if ON_K230:
            fpioa = FPIOA()
            fpioa.set_function(speaker_pin, FPIOA.GPIO0 + speaker_pin, ie=0, oe=1)
            self._amp = Pin(speaker_pin, Pin.OUT, pull=Pin.PULL_NONE, drive=7)
            self._amp.value(0)
        else:
            self._amp = None

    def _enable(self, on):
        if self._amp is not None:
            self._amp.value(1 if on else 0)

    def _play_pcm(self, pcm_bytes, rate=SAMPLE_RATE):
        if not ON_K230 or not pcm_bytes:
            return
        self._enable(True)
        p = None
        stream = None
        try:
            p = PyAudio()
            stream = p.open(format=paInt16, channels=1, rate=rate, output=True)
            chunk = 1280
            for i in range(0, len(pcm_bytes), chunk):
                stream.write(pcm_bytes[i : i + chunk])
        except Exception as e:
            print("[TTS] audio output err:", e)
        finally:
            try:
                if stream is not None:
                    stream.stop_stream()
                    stream.close()
                if p is not None:
                    p.terminate()
            except Exception:
                pass
            self._enable(False)

    def beep(self, freq=1400, duration_ms=90):
        n = int(SAMPLE_RATE * duration_ms / 1000)
        buf = bytearray(n * 2)
        step = 2.0 * math.pi * freq / SAMPLE_RATE
        for i in range(n):
            env = 1.0 - (i / n)
            val = int(12000 * env * math.sin(step * i))
            struct.pack_into("<h", buf, i * 2, val)
        self._play_pcm(bytes(buf))

    def synthesize_pcm(self, text):
        """Generate 16 kHz 16-bit PCM formant speech offline from ASCII text."""
        out = bytearray()
        f0_base = 145.0
        seed = 12345
        for idx, ch in enumerate(text.lower()[:96]):
            f1, f2, dur_ms, voiced = self._PHONEMES.get(ch, (420, 1400, 45, True))
            n = int(SAMPLE_RATE * dur_ms / 1000)
            seg = bytearray(n * 2)
            if f1 == 0 and f2 == 0:
                out.extend(seg)
                continue
            f0 = f0_base * (1.0 + 0.08 * math.sin(idx * 0.45))
            for i in range(n):
                t = i / SAMPLE_RATE
                env = math.sin(math.pi * i / max(1, n - 1))
                if voiced:
                    s = (
                        0.50 * math.sin(2.0 * math.pi * f0 * t)
                        + 0.32 * math.sin(2.0 * math.pi * f1 * t)
                        + 0.18 * math.sin(2.0 * math.pi * f2 * t)
                    )
                else:
                    seed = (1103515245 * seed + 12345) & 0x7FFFFFFF
                    noise = ((seed >> 16) / 16384.0) - 1.0
                    s = 0.35 * noise * math.sin(2.0 * math.pi * max(1200, f2) * t)
                val = max(-32000, min(32000, int(14000 * env * s)))
                struct.pack_into("<h", seg, i * 2, val)
            out.extend(seg)
        return bytes(out)

    def speak(self, text):
        print(f"[TTS] Speaking: {text}")
        slug = "".join(c if c.isalnum() else "_" for c in text.lower())[:28].strip("_")
        wav_path = f"/sdcard/audio/tts_{slug}.wav"
        try:
            with open(wav_path, "rb") as f:
                data = f.read()
                if len(data) > 44:
                    self._play_pcm(data[44:])
                    return
        except OSError:
            pass
        self._play_pcm(self.synthesize_pcm(text))


def write_wav_header(f, sample_rate, num_channels, bits_per_sample, data_bytes):
    byte_rate = sample_rate * num_channels * bits_per_sample // 8
    block_align = num_channels * bits_per_sample // 8
    f.seek(0)
    f.write(
        struct.pack(
            "<4sI4s4sIHHIIHH4sI",
            b"RIFF",
            36 + data_bytes,
            b"WAVE",
            b"fmt ",
            16,
            1,
            num_channels,
            sample_rate,
            byte_rate,
            block_align,
            bits_per_sample,
            b"data",
            data_bytes,
        )
    )


def record_mp4_and_wav(btn, tts):
    """
    Hardware H.264 + G.711u MP4 muxer (`Mp4Container`) + parallel WAV audio capture.
    Stops cleanly when the Top-Right KEY button (GPIO 61) is pressed again.
    """
    mp4_path = next_numbered_path(RECORDINGS_DIR, "rec_", ".mp4")
    wav_path = mp4_path[:-4] + ".wav"

    # Speak custom /sdcard/tts.txt if present, else announce recording start
    spoken = "Recording video and audio"
    try:
        with open(TTS_TEXT_FILE, "r") as tf:
            custom = tf.read().strip()
            if custom:
                spoken = custom
    except OSError:
        pass
    tts.speak(spoken)

    # Record standalone 16 kHz WAV audio clip (brief companion audio) + hardware MP4 video+audio
    print(f"[REC] Starting MP4={mp4_path} + WAV={wav_path}")
    mp4_muxer = Mp4Container()
    mp4_cfg = Mp4CfgStr(mp4_muxer.MP4_CONFIG_TYPE_MUXER)
    mp4_cfg.SetMuxerCfg(
        mp4_path,
        mp4_muxer.MP4_CODEC_ID_H264,
        RECORD_W,
        RECORD_H,
        mp4_muxer.MP4_CODEC_ID_G711U,
    )
    mp4_muxer.Create(mp4_cfg)
    mp4_muxer.Start()

    # Optional parallel WAV capture via PyAudio input (falls back gracefully if audio device busy by MP4 muxer)
    pa = None
    ai_stream = None
    wav_f = None
    wav_bytes = 0
    try:
        pa = PyAudio()
        ai_stream = pa.open(format=paInt16, channels=1, rate=SAMPLE_RATE, input=True, frames_per_buffer=640)
        wav_f = open(wav_path, "wb")
        wav_f.write(b"\x00" * 44)
    except Exception as e:
        print("[REC] Audio already owned by MP4 muxer (audio is embedded inside MP4):", e)
        ai_stream = None
        wav_f = None

    t_start = time.ticks_ms()
    frames = 0
    try:
        # Wait for release of the initiating long press
        while btn.is_pressed():
            mp4_muxer.Process()
            time.sleep_ms(10)

        while True:
            os.exitpoint()
            mp4_muxer.Process()
            frames += 1
            if ai_stream is not None and wav_f is not None:
                try:
                    pcm = ai_stream.read(640)
                    if pcm:
                        wav_f.write(pcm)
                        wav_bytes += len(pcm)
                except Exception:
                    pass
            ev = btn.poll()
            if ev in ("short", "long"):
                break
    finally:
        mp4_muxer.Stop()
        mp4_muxer.Destroy()
        if wav_f is not None:
            write_wav_header(wav_f, SAMPLE_RATE, 1, 16, wav_bytes)
            wav_f.close()
        if ai_stream is not None:
            try:
                ai_stream.stop_stream()
                ai_stream.close()
                pa.terminate()
            except Exception:
                pass
        gc.collect()

    dur_s = time.ticks_diff(time.ticks_ms(), t_start) / 1000.0
    print(f"[REC] Saved {mp4_path} ({frames} mux steps, {dur_s:.1f}s)")
    tts.speak("Recording saved")
    return mp4_path


def main():
    if not ON_K230:
        print("[button_media_app] Requires Kendryte K230 CanMV runtime.")
        return

    os.exitpoint(os.EXITPOINT_ENABLE)
    ensure_dir(CAPTURES_DIR)
    ensure_dir(RECORDINGS_DIR)

    btn = TopRightKeyButton(pin_num=61, long_ms=LONG_PRESS_MS)
    tts = K230SpeakerTTS(speaker_pin=48)

    def start_live_preview():
        sensor = Sensor(id=2)
        sensor.reset()
        sensor.set_framesize(width=DISPLAY_W, height=DISPLAY_H, chn=0)
        sensor.set_pixformat(Sensor.RGB888, chn=0)
        Display.init(Display.ST7701, width=DISPLAY_W, height=DISPLAY_H, osd_num=2, to_ide=True)
        MediaManager.init()
        sensor.run()
        return sensor

    def stop_live_preview(sensor):
        try:
            sensor.stop()
        except Exception:
            pass
        try:
            Display.deinit()
        except Exception:
            pass
        try:
            MediaManager.deinit()
        except Exception:
            pass
        gc.collect()

    sensor = start_live_preview()
    toast = "KEY (TOP-RIGHT): SHORT=PHOTO | LONG=TTS+MP4+AUDIO"
    toast_until = time.ticks_add(time.ticks_ms(), 5000)
    clock = time.clock()

    try:
        while True:
            os.exitpoint()
            clock.tick()
            img = sensor.snapshot(chn=0)
            ev = btn.poll()

            if ev == "short":
                pic_path = next_numbered_path(CAPTURES_DIR, "pic_", ".jpg")
                img.save(pic_path, quality=92)
                print(f"[CAM] Saved photo: {pic_path}")
                tts.beep(1600, 75)
                toast = f"SAVED: {pic_path}"
                toast_until = time.ticks_add(time.ticks_ms(), 2500)

            elif ev == "long":
                # Hand media manager over to hardware H.264 + G.711u Mp4Container + TTS
                stop_live_preview(sensor)
                saved_mp4 = record_mp4_and_wav(btn, tts)
                sensor = start_live_preview()
                toast = f"SAVED MP4+AUDIO: {saved_mp4}"
                toast_until = time.ticks_add(time.ticks_ms(), 3500)
                continue

            fps = clock.fps()
            img.draw_rectangle(0, 0, DISPLAY_W, 34, color=(11, 15, 23), fill=True)
            img.draw_string_advanced(
                10, 7, 16,
                f"ADULT-CAM | {fps:4.1f} FPS | SHORT:PIC  LONG:TTS+MP4",
                color=(56, 189, 248),
            )
            if time.ticks_diff(toast_until, time.ticks_ms()) > 0:
                img.draw_rectangle(0, DISPLAY_H - 36, DISPLAY_W, 36, color=(19, 26, 38), fill=True)
                img.draw_string_advanced(12, DISPLAY_H - 28, 16, toast[:58], color=(34, 197, 94))

            Display.show_image(img)
    finally:
        stop_live_preview(sensor)


if __name__ == "__main__":
    main()
