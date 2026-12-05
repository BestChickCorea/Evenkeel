#!/usr/bin/env python3
"""Turn evk_capture's wave recordings of the original synth into an Evenkeel sample folder.

    waves_to_samples.py CAPTURE_DIR OUT_DIR [--gain DB]

CAPTURE_DIR is an evk_capture output folder (manifest.json beside the "waves" and "waves card ..." folders). Every
recorded note becomes one WAV in OUT_DIR, named so File > Wave sounds > Your sample folder... picks it up:
"P001 F#0 Piano.wav" (preset wave 1, root F#0) and "C001 C3 Drums 1 wave 1.wav" (card wave 1). Twelve notes a wave
make a multi-sample, as the synth itself pitch-shifts its own few roots.

The synth's preset waves are short attacks followed by a sustain loop, and the test voice holds them at a flat
envelope, so each recording repeats its loop exactly once the attack is over. The loop is found by correlation (the
smallest repeat that matches as well as any longer one), moved as early as it still matches, and given a short
crossfade so it can't click. Waves that die away while held (drums, the muted guitar) are kept as one-shots.

Levels keep the recordings' own balance between waves, and the files keep the recordings' own level (16-bit). One
overall gain goes in the folder's gain.txt, which Evenkeel applies when it loads the folder: --gain DB (default +4.0,
measured in 0.27 so that the waves sit against FM elements as they do on the original synth: with gain.txt at 0,
Evenkeel plays the files 13.2 dB under the recordings, and plays FM 9.2 dB under).
Needs numpy and ffmpeg. These are recordings of your own synth: they're for you, not for passing on.
"""
import argparse, json, os, re, struct, subprocess, sys
import numpy as np

SR_DEFAULT = 48000

def load(path):
    probe = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'a:0', '-show_entries', 'stream=channels,sample_rate',
                            '-of', 'csv=p=0', path], capture_output=True, text=True).stdout.strip().split(',')
    sr, ch = int(probe[0]), int(probe[1])
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-f', 'f32le', '-acodec', 'pcm_f32le', '-'], capture_output=True).stdout
    return np.frombuffer(raw, dtype=np.float32).reshape(-1, ch).mean(axis=1).astype(np.float64), sr

def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(x ** 2)) + 1e-12) if len(x) else -240.0

def ncc(sig, ref):
    """normalized cross-correlation of ref against every window of sig (FFT)"""
    n, w = len(sig), len(ref)
    size = 1 << int(np.ceil(np.log2(n + w)))
    c = np.fft.irfft(np.fft.rfft(sig, size) * np.conj(np.fft.rfft(ref, size)), size)[:n - w + 1]
    e = np.sqrt(np.maximum(np.convolve(sig ** 2, np.ones(w), 'valid'), 0)) * np.sqrt((ref ** 2).sum()) + 1e-12
    return c / e

def settled(x, sr, lo, end, L):
    """the first time from `lo` at which the sound's spectrum (and level) is the sustain's, as at the end of the hold"""
    W = max(int(0.04 * sr), 4 * L)
    if end - W - lo < W:
        return lo
    win = np.hanning(W)
    def spec(a):
        return 20 * np.log10(np.abs(np.fft.rfft(x[a:a + W] * win)) + 1e-9)
    ref = spec(end - W)
    keep = ref > ref.max() - 45                       # the sustain's own partials, not its noise floor
    w = np.ones(int(keep.sum())) / max(1, int(keep.sum()))   # every partial counts alike: the top ones carry the brightness
    step = int(0.005 * sr)
    for t in range(lo, end - 2 * W, step):
        d = spec(t)[keep] - ref[keep]
        lvl = float(np.sum(w * d))                    # level difference (energy-weighted)
        shape = float(np.sqrt(np.sum(w * (d - lvl) ** 2)))
        if abs(lvl) < 0.5 and shape < 0.8:
            return t
    return end - 2 * W

def find_loop(x, sr, on, off):
    """(loop start, loop length, match) inside the held part, or None for a one-shot"""
    end = off - int(0.05 * sr)
    W = int(0.03 * sr)
    if end - W - on < int(0.1 * sr):
        return None
    ref = x[end - W:end]
    lo = on + int(0.03 * sr)
    r = ncc(x[lo:end], ref)
    lag = (end - W) - (np.arange(len(r)) + lo)
    r = np.where(lag >= int(0.004 * sr), r, -1.0)
    best = float(r.max())
    cand = np.where(r >= best - 0.0003)[0]
    L = int(lag[cand[np.argmin(lag[cand])]])
    # the loop as early as it still matches: [s, s + L) against [s + L, s + 2L)
    chk = min(L, int(0.05 * sr))
    need = 0.999 if best > 0.999 else best - 0.002
    s = end - L - W
    # Not before the sound has settled into its sustain. Next periods match each other all through the attack, so that
    # alone put loops inside it: a bright early cycle repeated forever (0.27.30: AntgBass's C3 loop was 3-15 dB too
    # bright in every harmonic against the synth's own held note). So: not in the first 0.35 s, and not before the spectrum
    # is within about 1 dB of the end's.
    settle = settled(x, sr, on + int(0.35 * sr), end, L)
    for t in range(settle, end - L - chk, int(0.005 * sr)):
        a, b = x[t:t + chk], x[t + L:t + L + chk]
        if np.dot(a, b) / (np.sqrt(np.dot(a, a) * np.dot(b, b)) + 1e-12) >= need:
            s = t
            break
    if best < 0.99:
        # no exact repeat inside the recording (a low note plays the synth's loop slower than the note was held):
        # a long loop over the last part, with a long crossfade, sounds like the sustain instead of buzzing
        L = min(int(1.0 * sr), end - on - int(0.3 * sr))
        s = end - L
    return s, L, best

def crossfade(y, s, L, sr, match=1.0):
    """blend the end of the loop into what came before its start, so the jump back is seamless"""
    xf = min(L // 3, int((0.012 if match >= 0.99 else 0.12) * sr), s)
    if xf < 8:
        return y
    a = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, xf))
    e = s + L
    y[e - xf:e] = y[e - xf:e] * (1 - a) + y[s - xf:s] * a
    return y

def write_wav(path, data, sr, root, loop):
    pcm = np.clip(np.round(data * 32767), -32768, 32767).astype('<i2').tobytes()
    chunks = [b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, sr, sr * 2, 2, 16), b'data' + struct.pack('<I', len(pcm)) + pcm]
    if len(pcm) & 1:
        chunks[-1] += b'\0'
    loops = [loop] if loop else []
    smpl = struct.pack('<IIIIIIIII', 0, 0, int(round(1e9 / sr)), root, 0, 0, 0, len(loops), 0)
    for k, (a, b) in enumerate(loops):
        smpl += struct.pack('<IIIIII', k, 0, a, b - 1, 0, 0)        # end is inclusive in a smpl chunk
    chunks.append(b'smpl' + struct.pack('<I', len(smpl)) + smpl)
    body = b'WAVE' + b''.join(chunks)
    open(path, 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)

NOTE = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}
def note_number(name):
    m = re.match(r'^([A-G])(#?)(-?\d)$', name)
    return NOTE[m.group(1)] + (1 if m.group(2) else 0) + 12 * (int(m.group(3)) + 2) if m else None

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('capture'); ap.add_argument('out')
    ap.add_argument('--gain', type=float, default=None, help='overall gain in dB, written to gain.txt (default +4.0)')
    ap.add_argument('--only', default='', help='take name prefix (testing)')
    a = ap.parse_args()
    man = json.load(open(os.path.join(a.capture, 'manifest.json')))
    lat = float(man.get('latencyMs', 0) or 0)
    takes = [t for t in man['takes'] if t['section'].startswith('waves') and t['name'].startswith(a.only)]
    gain_db = a.gain
    if gain_db is None:
        gain_db = 4.0
    gain = 1.0          # the files stay at the recordings' level; gain.txt carries the gain
    os.makedirs(a.out, exist_ok=True)
    report, peak_all = [], 0.0
    clips = []
    for t in takes:
        x, sr = load(os.path.join(a.capture, t['file']))
        ev = [e for e in t['events'] if e['midi'].startswith(('90', '80'))]
        on = ev[0]['sentAtSample'] + int(lat * sr / 1000)
        off = ev[-1]['sentAtSample'] + int(lat * sr / 1000)
        nm = t['name'].rsplit(' ', 1)
        root = note_number(nm[1])
        held = x[on:off]
        if len(held) < sr // 10 or np.abs(held).max() < 1e-3:
            report.append((t['name'], 'silent', '', ''))
            continue
        peak_db = rms_db(held[:int(0.1 * sr)]) if len(held) > sr // 10 else rms_db(held)
        top = max(rms_db(held[i:i + sr // 50]) for i in range(0, max(1, len(held) - sr // 50), sr // 100))
        end_db = rms_db(held[-int(0.1 * sr):])
        pre = int(0.001 * sr)
        start = max(0, on - pre)
        loop = None
        if end_db > top - 30:
            found = find_loop(x, sr, on, off)
            if found:
                s, L, match = found
                y = crossfade(x.copy(), s, L, sr, match)[start:s + L]
                loop = (s - start, s + L - start)
                report.append((t['name'], 'loop', f'{L / sr * 1000:.1f} ms', f'{match:.4f}'))
        if loop is None:      # dies away while held: a one-shot, kept until it's below -70 dB of its top (or the recording ends)
            env = np.array([rms_db(x[i:i + sr // 100]) for i in range(on, len(x) - sr // 100, sr // 100)])
            below = np.where(env < top - 70)[0]
            stop = on + (int(below[0]) + 1) * (sr // 100) if len(below) else len(x)
            y = x[start:stop].copy()
            fade = min(len(y) // 4, int(0.01 * sr))
            y[-fade:] *= np.linspace(1, 0, fade)
            report.append((t['name'], 'one-shot', f'{len(y) / sr * 1000:.0f} ms', ''))
        y = y * gain
        peak_all = max(peak_all, float(np.abs(y).max()))
        kind, num = t['name'][0], int(t['name'][1:4])
        label = t['name'][5:].rsplit(' ', 1)[0]
        label = re.sub(r'[\\/:*?"<>|]', '_', label)
        fn = f'{kind}{num:03d} {nm[1]} {label}.wav'
        clips.append((os.path.join(a.out, fn), y, sr, root, loop))
    # one overall gain for all of them: if anything would clip, everything comes down together
    scale = 0.98 / peak_all if peak_all > 0.98 else 1.0
    for path, y, sr, root, loop in clips:
        write_wav(path, y * scale, sr, root, loop)
    with open(os.path.join(a.out, 'gain.txt'), 'w') as f:
        f.write(f'{gain_db + 20 * np.log10(1 / scale):+.1f}\n')
    with open(os.path.join(a.out, 'waves_report.tsv'), 'w') as f:
        f.write('take\tkind\tlength\tloop match\n')
        for r in report:
            f.write('\t'.join(r) + '\n')
    loops = [r for r in report if r[1] == 'loop']
    weak = [r for r in loops if float(r[3]) < 0.99]
    print(f'{len(clips)} files in {a.out}: {len(loops)} looped ({len(weak)} with a loop matching under 0.99), '
          f'{sum(r[1] == "one-shot" for r in report)} one-shots, {sum(r[1] == "silent" for r in report)} silent'
          + (f'; everything lowered {20 * np.log10(scale):.1f} dB to stay under full scale' if scale < 1 else ''))

if __name__ == '__main__':
    main()
