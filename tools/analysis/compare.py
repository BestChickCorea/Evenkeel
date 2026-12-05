#!/usr/bin/env python3
"""Compare evk_capture recordings of the original synth with Evenkeel playing the same takes.

    compare.py HARDWARE_DIR EVENKEEL_DIR [--out DIR]     measures both, writes report.md and metrics.csv
    compare.py --selfcheck EVENKEEL_DIR [--out DIR]      measures Evenkeel's own renders against the values Evenkeel
                                                         says it produces (checks the measurements themselves)

Both folders are evk_capture output folders (manifest.json beside the section folders). The Evenkeel side comes from
`evk_capture --dry-run DIR --disk ...` with the same disk files. Takes are matched by name; sections by name with
spaces and underscores treated alike. Needs numpy and ffmpeg.
"""
import argparse, csv, json, math, os, re, subprocess, sys
from collections import defaultdict
import numpy as np

A3 = 440.0          # note 69 (Yamaha A3, the A above middle C)

# ------------------------------------------------------------------ loading
def norm_section(s):
    return re.sub(r'[\s_]+', ' ', s).strip().lower()

def load_manifest(folder):
    m = json.load(open(os.path.join(folder, 'manifest.json')))
    takes = {}
    for t in m['takes']:
        takes[(norm_section(t['section']), t['name'])] = t
    return m, takes

_audio_cache = {}
def audio(folder, take):
    """(samples x channels float array, sample rate)"""
    path = os.path.join(folder, take['file'])
    if path in _audio_cache:
        return _audio_cache[path]
    probe = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'a:0', '-show_entries', 'stream=channels,sample_rate',
                            '-of', 'csv=p=0', path], capture_output=True, text=True).stdout.strip().split(',')
    sr, ch = int(probe[0]), int(probe[1])
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-f', 'f32le', '-acodec', 'pcm_f32le', '-'], capture_output=True).stdout
    x = np.frombuffer(raw, dtype=np.float32).reshape(-1, ch).astype(np.float64)
    _audio_cache.clear()
    _audio_cache[path] = (x, sr)
    return x, sr

def mono(x):
    return x.mean(axis=1) if x.ndim == 2 else x

def events(take, sr, latency_ms=0.0):
    """[(sample, bytes)] for the take's MIDI events, where they land in the recording"""
    out = []
    for e in take['events']:
        b = bytes.fromhex(e['midi'].replace(' ', ''))
        at = e.get('sentAtSample')
        s = at if at is not None and at >= 0 else e['ms'] * 0.001 * sr
        out.append((int(s + latency_ms * 0.001 * sr), b))
    return out

def note_spans(take, sr, latency_ms=0.0):
    """[(start, end, note, velocity)] in samples"""
    on, spans = {}, []
    for s, b in events(take, sr, latency_ms):
        st = b[0] & 0xF0
        if st == 0x90 and b[2] > 0:
            on[b[1]] = (s, b[2])
        elif st in (0x80, 0x90) and b[1] in on:
            s0, v = on.pop(b[1])
            spans.append((s0, s, b[1], v))
    return sorted(spans)

# ------------------------------------------------------------------ signal measures
def envelope_db(x, sr, win_ms=5.0):
    """RMS level in dB every win_ms (returns times in s, dB)"""
    x = mono(x)
    n = max(1, int(sr * win_ms / 1000))
    m = len(x) // n
    if m == 0:
        return np.zeros(1), np.full(1, -120.0)
    r = np.sqrt(np.mean(x[:m * n].reshape(m, n) ** 2, axis=1) + 1e-20)
    return (np.arange(m) + 0.5) * n / sr, 20 * np.log10(r)

def first_cross(t, y, level, start=0.0, rising=True):
    idx = np.where(t >= start)[0]
    for i in idx:
        if (y[i] >= level) if rising else (y[i] <= level):
            return t[i]
    return None

def onset(x, sr, after_s=0.0, rel_db=-20.0):
    """time where the level first gets within rel_db of its peak, after after_s"""
    t, e = envelope_db(x, sr, 2.0)
    pk = e[t >= after_s].max() if np.any(t >= after_s) else e.max()
    return first_cross(t, e, pk + rel_db, after_s)

def steady_db(x, sr, a, b):
    t, e = envelope_db(x[a:b], sr, 10.0)
    if len(e) < 3:
        return float('nan')
    k = len(e) // 4
    return float(np.median(e[k:len(e) - k])) if len(e) > 8 else float(np.median(e))

def pitch_track(x, sr, frame_ms=40.0, hop_ms=10.0, fmin=40.0, fmax=2000.0):
    """frame times (s) and frequency (Hz, nan where unvoiced): autocorrelation with parabolic refinement"""
    x = mono(x)
    n, h = int(sr * frame_ms / 1000), int(sr * hop_ms / 1000)
    lo, hi = int(sr / fmax), int(sr / fmin)
    ts, fs = [], []
    for i in range(0, len(x) - n - hi, h):
        f = x[i:i + n + hi]
        if np.sqrt(np.mean(f[:n] ** 2)) < 1e-4:
            ts.append((i + n / 2) / sr); fs.append(np.nan); continue
        a = f[:n] - f[:n].mean()
        ac = np.array([np.dot(a, f[k:k + n] - f[k:k + n].mean()) for k in range(lo, hi)])
        ac /= (np.dot(a, a) + 1e-20)
        k = int(np.argmax(ac))
        # prefer the first strong peak (avoids octave errors)
        good = np.where(ac > 0.9 * ac[k])[0]
        if len(good):
            k0 = good[0]
            while k0 + 1 < len(ac) and ac[k0 + 1] > ac[k0]:
                k0 += 1
            k = k0
        if 0 < k < len(ac) - 1:
            y0, y1, y2 = ac[k - 1], ac[k], ac[k + 1]
            d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2 + 1e-20)
        else:
            d = 0.0
        ts.append((i + n / 2) / sr); fs.append(sr / (lo + k + d) if ac[k] > 0.5 else np.nan)
    return np.array(ts), np.array(fs)

def median_pitch(x, sr):
    t, f = pitch_track(x, sr)
    f = f[~np.isnan(f)]
    return float(np.median(f)) if len(f) else float('nan')

def cents(f, ref):
    return 1200 * math.log2(f / ref) if f > 0 and ref > 0 else float('nan')

def mod_rate(y, frame_rate, fmin=0.03, fmax=40.0):
    """dominant modulation frequency of a series (Hz); nan if under ~1.5 cycles fit"""
    y = np.asarray(y, dtype=float)
    y = y[~np.isnan(y)]
    if len(y) < 16:
        return float('nan')
    y = y - np.polyval(np.polyfit(np.arange(len(y)), y, 1), np.arange(len(y)))
    pad = 8 * len(y)
    spec = np.abs(np.fft.rfft(y * np.hanning(len(y)), pad))
    freqs = np.fft.rfftfreq(pad, 1 / frame_rate)
    lo = max(fmin, 1.5 * frame_rate / len(y))
    band = (freqs >= lo * 0.8) & (freqs <= fmax)
    if not np.any(band) or spec[band].max() < 1e-9:
        return float('nan')
    f = float(freqs[band][np.argmax(spec[band])])
    if spec[band].max() < 8 * np.median(spec[band]):
        return float('nan')       # no clear modulation
    return f if f >= lo else float('nan')      # fewer than 1.5 cycles in the take: can't tell

def inst_freq(x, sr, out_rate=1000):
    """instantaneous frequency (Hz) of a single-partial signal from its analytic signal, averaged to out_rate"""
    from scipy.signal import hilbert
    x = mono(x)
    ph = np.unwrap(np.angle(hilbert(x)))
    f = np.diff(ph) * sr / (2 * np.pi)
    n = int(sr / out_rate)
    m = len(f) // n
    return f[:m * n].reshape(m, n).mean(axis=1)

def sideband_rate(x, sr, f0, fmax=120.0):
    """vibrato rate from the spacing of the strongest sideband next to the carrier f0 (for rates a pitch track can't follow)"""
    x = mono(x)
    seg = x[len(x) // 8: 7 * len(x) // 8]
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), 4 * len(seg)))
    freqs = np.fft.rfftfreq(4 * len(seg), 1 / sr)
    c = int(np.argmax(np.where(np.abs(freqs - f0) < f0 * 0.1, spec, 0)))
    sel = (np.abs(freqs - freqs[c]) > 2.0) & (np.abs(freqs - freqs[c]) < fmax)
    if not np.any(sel):
        return float('nan')
    k = np.argmax(np.where(sel, spec, 0))
    return float(abs(freqs[k] - freqs[c])) if spec[k] > 0.05 * spec[c] else float('nan')

def harmonic_levels(x, sr, f0, count=200):
    """level (dB) of each harmonic of f0 in the sustained middle of x"""
    x = mono(x)
    n = len(x)
    seg = x[n // 4: 3 * n // 4]
    w = np.hanning(len(seg))
    spec = np.abs(np.fft.rfft(seg * w)) + 1e-12
    freqs = np.fft.rfftfreq(len(seg), 1 / sr)
    out = []
    for k in range(1, count + 1):
        f = f0 * k
        if f > sr / 2 - 100:
            break
        band = (freqs > f * 0.97) & (freqs < f * 1.03)
        out.append((f, 20 * np.log10(spec[band].max()) if np.any(band) else -240.0))
    return out

def cutoff_from(levels, ref_levels, highpass=False, drop=3.0):
    """frequency where a take's harmonics fall `drop` dB below the reference take's (interpolated), nan if never"""
    pairs = [(f, l - r) for (f, l), (_, r) in zip(levels, ref_levels)]
    if not pairs:
        return float('nan')
    base = 0.0      # same wave at the same level: away from the cutoff the two match
    seq = pairs if not highpass else list(reversed(pairs))
    prev = None
    for f, d in seq:
        if d - base <= -drop:
            if prev is None:
                return f
            (f0, d0) = prev
            frac = (-drop - (d0 - base)) / ((d - base) - (d0 - base) + 1e-12)
            return float(math.exp(math.log(f0) + frac * (math.log(f) - math.log(f0))))
        prev = (f, d)
    return float('nan')

def decay_slope(t, e, start, stop_db_below=40.0):
    """dB per second fitted from `start` while the level is within 3..stop dB of where it starts"""
    i0 = np.searchsorted(t, start)
    if i0 >= len(e) - 3:
        return float('nan')
    top = e[i0]
    sel = [i for i in range(i0, len(e)) if top - stop_db_below <= e[i] <= top - 3]
    if len(sel) < 4:
        sel = list(range(i0, min(len(e), i0 + 20)))
    if len(sel) < 3:
        return float('nan')
    return float(np.polyfit(t[sel], e[sel], 1)[0])

def rt60(x, sr, start_s):
    """reverb time from the Schroeder backward integral after start_s (fit -5..-25 dB, scaled to 60)"""
    x = mono(x)[int(start_s * sr):]
    if len(x) < sr // 10:
        return float('nan')
    edc = np.cumsum((x ** 2)[::-1])[::-1]
    edc = 10 * np.log10(edc / (edc[0] + 1e-20) + 1e-20)
    t = np.arange(len(edc)) / sr
    sel = (edc <= -5) & (edc >= -25)
    if sel.sum() < 10:
        return float('nan')
    slope = np.polyfit(t[sel], edc[sel], 1)[0]
    return float(-60 / slope) if slope < 0 else float('nan')

# ------------------------------------------------------------------ per-family measurements
def measure(folder, take, latency_ms=0.0):
    """{metric: value} for one take"""
    x, sr = audio(folder, take)
    name = take['name']
    spans = note_spans(take, sr, latency_ms)
    out = {}
    if not spans:
        return out
    s0, s1, note, vel = spans[0]
    t, e = envelope_db(x, sr, 2.0)
    on_s, off_s = s0 / sr, s1 / sr
    pk = float(e.max())
    out['peak_db'] = pk

    fam = re.sub(r'_[-\d]+$', '', name)
    if fam in ('fm_attack_r', 'awm_attack_r') or name.startswith(('fm_attack_r', 'awm_attack_r')):
        top = steady_db(x, sr, int((off_s - 0.5) * sr), s1)
        a = first_cross(t, e, top - 20, on_s - 0.01)
        b = first_cross(t, e, top - 1, on_s - 0.01)
        out['rise_to_-1dB_ms'] = (b - (a if a else on_s)) * 1000 if b else float('nan')
        out['rise_-20_to_-1dB_ms'] = (b - a) * 1000 if a and b else float('nan')
    elif name.startswith(('fm_decay_r', 'fm_ratescale7')):
        if name.startswith('fm_ratescale7'):
            for i, (a_, b_, n_, v_) in enumerate(spans):
                tt, ee = envelope_db(x[a_:b_], sr, 5.0)
                out[f'decay_db_per_s_note{n_}'] = decay_slope(tt, ee, tt[int(np.argmax(ee))])
        else:
            i = int(np.argmax(e))
            out['decay_db_per_s'] = decay_slope(t, e, t[i])
            c = first_cross(t, e, e[i] - 20, t[i], rising=False)
            out['time_to_-20dB_ms'] = (c - t[i]) * 1000 if c else float('nan')
    elif name.startswith(('fm_release_r', 'awm_release_r')):
        out['release_db_per_s'] = decay_slope(t, e, off_s + 0.005)
        lvl = np.interp(off_s, t, e)
        c = first_cross(t, e, lvl - 20, off_s, rising=False)
        out['release_to_-20dB_ms'] = (c - off_s) * 1000 if c else float('nan')
    elif name.startswith(('fm_level_', 'fm_levelcorr_', 'voice_volume_')):
        out['level_db'] = steady_db(x, sr, s0 + int(0.1 * sr), s1)
    elif name.startswith(('fm_velocity_sens', 'awm_velocity_sens', 'drum_velocity')):
        for a_, b_, n_, v_ in spans:
            seg = x[a_:min(len(x), b_ + int(0.05 * sr))]
            tt, ee = envelope_db(seg, sr, 5.0)
            out[f'vel{v_:03d}_db'] = float(ee.max()) if len(ee) else float('nan')
    elif name == 'midi_volume':
        cc = [(s, b[2]) for s, b in events(take, sr, latency_ms) if (b[0] & 0xF0) == 0xB0 and b[1] == 7]
        for (a_, b_, n_, v_) in spans:
            vol = [v for s, v in cc if s <= a_][-1] if any(s <= a_ for s, v in cc) else 127
            out[f'cc7_{vol:03d}_db'] = steady_db(x, sr, a_ + int(0.1 * sr), b_)
    elif name.startswith('fm_ratevel'):
        for a_, b_, n_, v_ in spans:
            seg = x[a_ - int(0.01 * sr):b_]
            tt, ee = envelope_db(seg, sr, 2.0)
            top = float(np.median(ee[-50:]))
            c = first_cross(tt, ee, top - 1)
            out[f'vel{v_:03d}_rise_ms'] = (c - 0.01) * 1000 if c else float('nan')
    elif name.startswith('fm_hold_'):
        o = onset(x, sr, on_s - 0.01)
        out['onset_delay_ms'] = (o - on_s) * 1000 if o else float('nan')
    elif name.startswith('lfo_speed_') or name.startswith('lfo_wave_') or name.startswith('lfo_delay_'):
        tt, ee = envelope_db(x[s0 + int(0.05 * sr):s1], sr, 5.0)
        out['tremolo_hz'] = mod_rate(ee, 200.0)
        if name.startswith('lfo_delay_'):
            sw = np.array([ee[max(0, i - 40):i + 40].max() - ee[max(0, i - 40):i + 40].min() for i in range(len(ee))])
            final = np.median(sw[-200:]) if len(sw) > 200 else sw.max()
            c = first_cross(tt, sw, 0.5 * final)
            out['depth_half_ms'] = c * 1000 + 50 if c is not None else float('nan')
        if name.startswith('lfo_wave_'):
            out['swing_db'] = float(np.percentile(ee, 95) - np.percentile(ee, 5))
    elif name.startswith('sublfo_speed_'):
        tt, ff = pitch_track(x[s0 + int(0.05 * sr):s1], sr, 30, 5)
        out['vibrato_hz'] = mod_rate(inst_freq(x[s0 + int(0.05 * sr):s1], sr), 1000.0, fmax=200.0)
        f = ff[~np.isnan(ff)]
        out['vibrato_depth_cents'] = float(1200 * np.log2(np.percentile(f, 95) / np.percentile(f, 5))) if len(f) > 10 else float('nan')
    elif name.startswith('peg_range_'):
        out['pitch_offset_cents'] = cents(median_pitch(x[s0 + int(0.2 * sr):s1], sr), A3)
    elif name.startswith('peg_rate_'):
        tt, ff = pitch_track(x[s0:s1], sr, 30, 5)
        cc = np.array([cents(f, A3) if f == f else np.nan for f in ff])
        start = np.nanmax(cc[:20]) if np.any(~np.isnan(cc[:20])) else float('nan')
        c = next((tt[i] for i in range(len(cc)) if cc[i] == cc[i] and abs(cc[i]) < 0.1 * abs(start)), None)
        out['start_offset_cents'] = float(start)
        out['glide_to_10pct_ms'] = c * 1000 if c is not None else float('nan')
    elif name.startswith('detune_'):
        tt, ee = envelope_db(x[s0 + int(0.1 * sr):s1], sr, 5.0)
        beat = mod_rate(10 ** (ee / 20), 200.0)
        out['beat_hz'] = beat
        out['detune_cents'] = cents(A3 + beat, A3) if beat == beat else float('nan')
    elif name.startswith(('filter_lpf_', 'filter_hpf_', 'filter_res_', 'filter_eg_', 'filter_egc_')):
        f0 = 110.0     # note 45, Yamaha A1
        out['_harmonics'] = harmonic_levels(x[s0:s1], sr, f0)
    elif name.startswith('awm_fine_'):
        out['pitch_hz'] = median_pitch(x[s0 + int(0.1 * sr):s1], sr)
    elif name.startswith('portamento_'):
        a2 = spans[1][0] if len(spans) > 1 else s0
        tt, ff = pitch_track(x[a2:], sr, 30, 5)
        target = 880.0
        c = next((tt[i] for i in range(len(ff)) if ff[i] == ff[i] and abs(cents(ff[i], target)) < 50), None)
        out['glide_ms'] = c * 1000 if c is not None else float('nan')
    elif name.startswith('random_pitch'):
        ps = [median_pitch(x[a_ + int(0.05 * sr):b_], sr) for a_, b_, _, _ in spans]
        cs = [cents(p, A3) for p in ps if p == p]
        out['pitch_spread_cents'] = float(np.std(cs)) if cs else float('nan')
        out['pitch_range_cents'] = float(max(cs) - min(cs)) if cs else float('nan')
    elif name.startswith('pan_'):
        if x.ndim == 2 and x.shape[1] == 2:
            tl, el = envelope_db(x[s0:s1, :1], sr, 20.0)
            tr, er = envelope_db(x[s0:s1, 1:], sr, 20.0)
            bal = el - er
            out['balance_start_db'] = float(np.median(bal[:5]))
            out['balance_end_db'] = float(np.median(bal[-10:]))
            out['balance_swing_hz'] = mod_rate(bal, 50.0)
    elif name.startswith('fx_rev_') or name.startswith('fx_revtime_'):
        tail_start = (spans[0][1] / sr) + 0.05
        out['rt60_s'] = rt60(x[:spans[1][0]] if len(spans) > 1 else x, sr, tail_start)
        late = mono(x)[int(tail_start * sr):spans[1][0] if len(spans) > 1 else len(x)]
        out['tail_db'] = float(20 * np.log10(np.sqrt(np.mean(late ** 2)) + 1e-12))
    elif name.startswith('fx_mod_'):
        tt, ee = envelope_db(x[s0:s1], sr, 5.0)
        out['mod_hz'] = mod_rate(ee, 200.0)
        if x.ndim == 2 and x.shape[1] == 2:
            l, r = x[s0:s1, 0], x[s0:s1, 1]
            out['stereo_corr'] = float(np.corrcoef(l, r)[0, 1]) if np.std(l) > 0 and np.std(r) > 0 else float('nan')
    return out

def measure_voice(folder, take, latency_ms=0.0):
    """per note of a voice take: peak level, spectral centroid, time to fall 20 dB after release"""
    x, sr = audio(folder, take)
    out = {}
    for a, b, n, v in note_spans(take, sr, latency_ms):
        seg = mono(x[a:min(len(x), b + int(1.5 * sr))])
        if len(seg) < sr // 10:
            continue
        t, e = envelope_db(seg, sr, 5.0)
        key = f'n{n}v{v}'
        out[key + '_peak_db'] = float(e.max())
        hold = seg[:b - a]
        if len(hold) > 2048:
            # power-weighted, over the frames within 30 dB of the loudest: a note that dies away while held would
            # otherwise be measured on the recording's hiss (broadband) on one side and digital silence on the other
            N, H = 2048, 1024
            frames = [hold[i:i + N] * np.hanning(N) for i in range(0, len(hold) - N + 1, H)]
            P = np.array([np.abs(np.fft.rfft(fr)) ** 2 for fr in frames])
            en = P.sum(axis=1)
            keep = en >= en.max() * 1e-3
            spec = P[keep].sum(axis=0)
            f = np.fft.rfftfreq(N, 1 / sr)
            out[key + '_centroid_hz'] = float((spec * f).sum() / (spec.sum() + 1e-20))
        rel = (b - a) / sr
        lvl = np.interp(rel, t, e)
        c = first_cross(t, e, lvl - 20, rel, rising=False)
        out[key + '_release20_ms'] = (c - rel) * 1000 if c else float('nan')
    return out

# ------------------------------------------------------------------ comparisons that need several takes
def filter_metrics(hw_takes, ev_takes, hw_dir, ev_dir, lat):
    """cutoff/resonance figures from the filter takes, measured against each side's own reference take"""
    rows = []
    def harm(folder, takes, name, l):
        t = takes.get(('calibration', name))
        return measure(folder, t, l).get('_harmonics') if t else None
    for side, folder, takes, l in (('hardware', hw_dir, hw_takes, lat), ('evenkeel', ev_dir, ev_takes, 0.0)):
        if folder is None:
            continue
        ref_lp = harm(folder, takes, 'filter_off', l) or harm(folder, takes, 'filter_lpf_120', l) or []
        ref_hp = harm(folder, takes, 'filter_hpf_0', l) or []
        ref_res = harm(folder, takes, 'filter_res_0', l) or []
        for (sec, name), t in takes.items():
            if sec != 'calibration' or not name.startswith('filter_'):
                continue
            h = measure(folder, t, l).get('_harmonics') or []
            if name.startswith('filter_lpf_') or name.startswith('filter_eg_') or name.startswith('filter_egc_'):
                rows.append((side, name, 'cutoff_hz', cutoff_from(h, ref_lp)))
            elif name.startswith('filter_hpf_'):
                rows.append((side, name, 'cutoff_hz', cutoff_from(h, ref_hp, highpass=True)))
            elif name.startswith('filter_res_') and ref_res:
                d = [(f, a - b) for (f, a), (_, b) in zip(h, ref_res)]
                f, g = max(d, key=lambda p: p[1]) if d else (float('nan'), float('nan'))
                rows.append((side, name, 'peak_gain_db', g))
                rows.append((side, name, 'peak_freq_hz', f))
    return rows

def fine_metrics(takes, folder, l, side):
    ref = takes.get(('calibration', 'awm_fine_0'))
    if not ref:
        return []
    f0 = measure(folder, ref, l).get('pitch_hz', float('nan'))
    rows = []
    for (sec, name), t in takes.items():
        if name.startswith('awm_fine_') and name != 'awm_fine_0':
            rows.append((side, name, 'cents_vs_fine0', cents(measure(folder, t, l).get('pitch_hz', float('nan')), f0)))
    return rows

# ------------------------------------------------------------------ what Evenkeel says it does (self-check)
def stated(take):
    """values Evenkeel's parameter labels state for a take, to check the measurements against"""
    s = take.get('settings', {}) or {}
    out = {}
    def label(k):
        v = s.get(k, '')
        return v.split(' = ', 1)[1] if isinstance(v, str) and ' = ' in v else ''
    name = take['name']
    if name.startswith('lfo_speed_'):
        l = label('lfoSpeed')
        m = re.match(r'([\d.]+) Hz', l); m2 = re.match(r'([\d.]+) s per cycle', l)
        if m: out['tremolo_hz'] = float(m.group(1))
        if m2: out['tremolo_hz'] = 1 / float(m2.group(1))
    if name.startswith('sublfo_speed_'):
        l = label('subSpeed')
        m = re.match(r'([\d.]+) Hz', l); m2 = re.match(r'([\d.]+) s per cycle', l)
        if m: out['vibrato_hz'] = float(m.group(1))
        if m2: out['vibrato_hz'] = 1 / float(m2.group(1))
    if name.startswith('filter_lpf_') or name.startswith('filter_hpf_'):
        l = label('sf1Cutoff')
        m = re.match(r'([\d.]+) (k?)Hz', l)
        if m: out['cutoff_hz'] = float(m.group(1)) * (1000 if m.group(2) else 1)
    if name.startswith('peg_range_'):
        r = {'1/2 octave': 600, '1 octave': 1200, '2 octaves': 2400, '1/8 octave': 150}.get(label('pegRange'))
        # pitch envelope at +63 of 64 steps (range is the whole span, half of it up)
        if r: out['pitch_offset_cents'] = r / 2 * 63 / 64
    return out

# ------------------------------------------------------------------ main
def fmt(v):
    if isinstance(v, float):
        return 'n/a' if v != v else (f'{v:.3g}' if abs(v) < 1000 else f'{v:.0f}')
    return str(v)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('hardware', nargs='?')
    ap.add_argument('evenkeel', nargs='?')
    ap.add_argument('--selfcheck')
    ap.add_argument('--out', default='comparison')
    ap.add_argument('--only', default='', help='comma-separated name prefixes')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    prefixes = [p for p in a.only.split(',') if p]
    keep = lambda n: not prefixes or any(n.startswith(p) for p in prefixes)

    if a.selfcheck:
        m, takes = load_manifest(a.selfcheck)
        rows = []
        for (sec, name), t in sorted(takes.items()):
            if sec != 'calibration' or not keep(name):
                continue
            meas = measure(a.selfcheck, t)
            for k, v in stated(t).items():
                got = meas.get(k)
                if got is not None:
                    err = (got / v - 1) * 100 if v else float('nan')
                    rows.append((name, k, v, got, err))
        for side, name, k, v in filter_metrics({}, takes, None, a.selfcheck, 0.0):
            st = stated(takes[('calibration', name)]).get(k)
            if st:
                rows.append((name, k, st, v, (v / st - 1) * 100 if v == v else float('nan')))
        with open(os.path.join(a.out, 'selfcheck.csv'), 'w', newline='') as f:
            w = csv.writer(f); w.writerow(['take', 'metric', 'evenkeel_states', 'measured', 'error_%'])
            w.writerows(rows)
        bad = [r for r in rows if not (r[4] == r[4]) or abs(r[4]) > 10]
        print(f'self-check: {len(rows)} measurements, {len(rows) - len(bad)} within 10% of what Evenkeel states')
        for r in bad:
            print('   ', r[0].ljust(18), r[1].ljust(20), 'states', fmt(r[2]), 'measured', fmt(r[3]))
        return

    hm, hw = load_manifest(a.hardware)
    em, ev = load_manifest(a.evenkeel)
    lat = float(hm.get('latencyMs', 0.0) or 0.0)
    rows = []        # (section, take, metric, hardware, evenkeel)
    for key, t in sorted(hw.items()):
        sec, name = key
        if key not in ev or not keep(name) or sec.startswith('waves') or sec in ('song', 'dumps'):
            continue
        if sec.startswith('voices'):
            h, e = measure_voice(a.hardware, t, lat), measure_voice(a.evenkeel, ev[key])
        else:
            h, e = measure(a.hardware, t, lat), measure(a.evenkeel, ev[key])
        for k in sorted(set(h) | set(e)):
            if k.startswith('_'):
                continue
            rows.append((sec, name, k, h.get(k, float('nan')), e.get(k, float('nan'))))
    for side, name, k, v in filter_metrics(hw, ev, a.hardware, a.evenkeel, lat):
        rows.append(('calibration', name, k, v if side == 'hardware' else None, v if side == 'evenkeel' else None))
    rows += [('calibration', n, k, v, None) for _, n, k, v in fine_metrics(hw, a.hardware, lat, 'hardware')]
    rows += [('calibration', n, k, None, v) for _, n, k, v in fine_metrics(ev, a.evenkeel, 0.0, 'evenkeel')]
    # merge the filter / fine rows measured side by side
    merged = {}
    for sec, name, k, h, e in rows:
        r = merged.setdefault((sec, name, k), [float('nan'), float('nan')])
        if h is not None: r[0] = h
        if e is not None: r[1] = e
    with open(os.path.join(a.out, 'metrics.csv'), 'w', newline='') as f:
        w = csv.writer(f); w.writerow(['section', 'take', 'metric', 'hardware', 'evenkeel', 'difference'])
        for (sec, name, k), (h, e) in sorted(merged.items()):
            w.writerow([sec, name, k, h, e, (e - h) if (h == h and e == e) else float('nan')])
    # report: per family, the measurements side by side; voices ranked by how far they are off
    lines = ['# Hardware vs Evenkeel', '', f'Latency from note to sound on the hardware: {lat:.1f} ms', '']
    fams = defaultdict(list)
    for (sec, name, k), (h, e) in sorted(merged.items()):
        fam = 'voices' if sec.startswith('voices') else re.sub(r'_?r?-?\d+$', '', name)
        fams[fam].append((name, k, h, e))
    for fam, items in fams.items():
        if fam == 'voices':
            continue
        lines += [f'## {fam}', '', '| take | measure | hardware | Evenkeel | Evenkeel / hardware |', '|---|---|---|---|---|']
        for name, k, h, e in items:
            ratio = e / h if (h == h and e == e and h not in (0,)) else float('nan')
            lines.append(f'| {name} | {k} | {fmt(h)} | {fmt(e)} | {fmt(ratio)} |')
        lines.append('')
    vs = defaultdict(list)
    for (sec, name, k), (h, e) in merged.items():
        if sec.startswith('voices') and h == h and e == e:
            if k.endswith('_peak_db'): vs[(sec, name)].append(abs(e - h))
            if k.endswith('_centroid_hz') and h > 0 and e > 0: vs[(sec, name)].append(abs(12 * math.log2(e / h)))
    if vs:
        lines += ['## Voices, furthest from the hardware first', '', '(score: mean of level differences in dB and brightness differences in semitones)', '',
                  '| voice | score |', '|---|---|']
        for (sec, name), d in sorted(vs.items(), key=lambda kv: -np.mean(kv[1])):
            lines.append(f'| {sec[7:]} / {name} | {np.mean(d):.1f} |')
    open(os.path.join(a.out, 'report.md'), 'w').write('\n'.join(lines) + '\n')
    print(f'{len(merged)} measurements -> {a.out}/report.md, {a.out}/metrics.csv')

if __name__ == '__main__':
    main()
