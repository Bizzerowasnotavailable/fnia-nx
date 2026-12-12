"""Build the sound pack for the Switch port from the extracted game data.

Usage:
    python tools/extract/pack_sound.py extracted build/sd/switch/fnia_nx/snd.bin

Every WAV of the game becomes one mono 22050 Hz 16-bit PCM sound. The game
volume of each sound is applied here, so the mixer needs no gain table. Mono
at 22050 Hz keeps the pack small: the 32 sounds take about 32 MB, where the
original files take about 380 MB.

Sound pack layout (little endian):
    "FNIS" | u32 version (1) | u32 sound count | u32 data offset
    entries, 48 bytes each:
      char name[32] | u32 rate | u32 offset (from data offset) | u32 frames
      | u32 reserved
    then the PCM samples, signed 16-bit mono.

GameMaker's play-sound actions use sound table indices, not names. The table
has four empty slots at the start (the game deleted those sounds), so an action
index of 19 is the extraction list entry 15 (snd_phonecall1).
"""

import json
import os
import struct
import sys
import wave

RATE = 22050


def read_mono(path, volume):
    """Return mono 22050 Hz samples of one WAV, with the volume applied."""
    with wave.open(path, 'rb') as w:
        channels = w.getnchannels()
        width = w.getsampwidth()
        rate = w.getframerate()
        frames = w.readframes(w.getnframes())
    if width != 2:
        raise SystemExit(f'{path}: expected 16-bit samples, got {width * 8}-bit')
    count = len(frames) // 2
    samples = struct.unpack('<%dh' % count, frames)
    if channels > 1:
        mono = []
        for i in range(0, count, channels):
            total = 0
            for c in range(channels):
                total += samples[i + c]
            mono.append(total / channels)
    else:
        mono = [float(s) for s in samples]
    if rate != RATE:
        # Linear resample. The game files are 44100, 22050 or 11025 Hz.
        step = rate / RATE
        out_len = int(len(mono) / step)
        mono = [mono[int(i * step)] for i in range(out_len)]
    scale = volume * 32767.0
    return [int(round(max(-1.0, min(1.0, s / 32768.0)) * scale)) for s in mono]


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    extracted, out_path = argv[1], argv[2]

    manifest = json.load(open(os.path.join(extracted, 'manifest.json')))
    blobs = []
    entries = []
    offset = 0
    for snd in manifest['sounds']:
        if 'file' not in snd:
            print('skip', snd['name'], '(no data)')
            continue
        samples = read_mono(os.path.join(extracted, snd['file']), snd['volume'])
        data = struct.pack('<%dh' % len(samples), *samples)
        entries.append((snd['name'], RATE, offset, len(samples)))
        blobs.append(data)
        print(f'{snd["name"]}: {len(samples) / RATE:.1f} s, {len(data) / 1024:.0f} KB')
        offset += len(data)

    data_offset = 16 + 48 * len(entries)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(b'FNIS' + struct.pack('<III', 1, len(entries), data_offset))
        for name, rate, off, frames in entries:
            f.write(struct.pack('<32sIIII', name.encode('ascii', 'replace'), rate, off,
                                frames, 0))
        for blob in blobs:
            f.write(blob)

    total = data_offset + offset
    print(f'{len(entries)} sounds -> {out_path} ({total} bytes, {total / 1e6:.1f} MB)')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
