#!/usr/bin/env python3
"""Measure the broad character of the original synth's waves on recordings of them, for Evenkeel's wave ROM.

    wave_targets.py SAMPLE_FOLDER [--gain DB] [--out core/WaveTargets.inc]
    wave_targets.py --rom ROM_FOLDER [--gain DB] --json OUT.json      (measures Evenkeel's ROM the same way, to compare)

SAMPLE_FOLDER is a folder made by waves_to_samples.py ("P001 C3 Piano.wav" ...: every preset wave and the Drums 1 card's
waves at 12 notes, F#0 to C6, with their loops). For each wave and note it measures the level in 27 third-octave bands
(40 Hz to 16 kHz) over the first 40 ms, 40-250 ms and 250 ms-1.5 s of a held note, the overall level at 10 moments from
2 ms to 1.28 s, and whether the wave holds on (has a loop), and writes them as core/WaveTargets.inc, which
core/WaveShape.cpp shapes Evenkeel's own synthesised waves towards. Only these broad numbers go into the source, never
the recordings. --gain is the folder's gain.txt (default 4.2). Needs numpy.
"""
import argparse, struct, glob, os, re, json, sys
import numpy as np

def read_wav(path):
    b = open(path,'rb').read()
    assert b[:4]==b'RIFF' and b[8:12]==b'WAVE'
    i=12; sr=None; ch=1; bits=16; data=None; loop=None; root=None
    while i+8<=len(b):
        cid=b[i:i+4]; n=struct.unpack('<I',b[i+4:i+8])[0]; c=b[i+8:i+8+n]
        if cid==b'fmt ':
            fmt,ch,sr=struct.unpack('<HHI',c[:8]); bits=struct.unpack('<H',c[14:16])[0]
        elif cid==b'data': data=c
        elif cid==b'smpl':
            root=struct.unpack('<I',c[12:16])[0]; nl=struct.unpack('<I',c[28:32])[0]
            if nl>0:
                s,e=struct.unpack('<II',c[36+8:36+16]); loop=(s,e+1)
        i+=8+n+(n&1)
    if bits==16: x=np.frombuffer(data,dtype='<i2').astype(np.float64)/32768
    elif bits==24:
        a=np.frombuffer(data,dtype=np.uint8).reshape(-1,3).astype(np.int32); v=(a[:,0]|(a[:,1]<<8)|(a[:,2]<<16)); v=np.where(v>=1<<23,v-(1<<24),v); x=v/8388608.0
    else: raise ValueError(bits)
    x=x.reshape(-1,ch).mean(axis=1)
    return x,sr,loop,root

NOTES=[30,36,42,48,54,60,66,72,78,84,90,96]
NAMES=['F#0','C1','F#1','C2','F#2','C3','F#3','C4','F#4','C5','F#5','C6']
CENT=40*2**(np.arange(27)/3.0)
EDGES=np.concatenate([CENT/2**(1/6),[CENT[-1]*2**(1/6)]])
SEGS=[(0,0.040),(0.040,0.250),(0.250,1.5)]
ENVT=[0.002,0.005,0.010,0.020,0.040,0.080,0.160,0.320,0.640,1.280]
DUR=1.6
def note_name_to_num(s):
    m=re.match(r'([A-G])(#?)(-?\d)$',s); base={'C':0,'D':2,'E':4,'F':5,'G':7,'A':9,'B':11}[m.group(1)]
    return base+(1 if m.group(2) else 0)+(int(m.group(3))+2)*12
def unroll(x,loop,step,n):
    pos=np.arange(n)*step
    if loop:
        ls,le=loop; L=le-ls
        pos=np.where(pos>=ls, ls+np.mod(pos-ls,L), pos)
        i0=np.floor(pos).astype(int); f=pos-i0; i1=i0+1
        i1=np.where(i1>=le, ls, i1)
    else:
        i0=np.floor(pos).astype(int); f=pos-i0; i1=i0+1
        ok=i1<len(x); out=np.zeros(n); i0c=np.minimum(i0,len(x)-1); i1c=np.minimum(i1,len(x)-1)
        out=(x[i0c]*(1-f)+x[i1c]*f)*ok; return out
    return x[i0]*(1-f)+x[i1]*f
def bands(seg,sr):
    if len(seg)<64: return np.full(27,-150.0)
    N=len(seg)
    if N>8192:   # Welch, 4096 Hann, 50%
        W=4096; F=16384; w=np.hanning(W); P=0; k=0
        for s in range(0,N-W+1,W//2): X=np.fft.rfft(seg[s:s+W]*w,F); P=P+np.abs(X)**2; k+=1
        P=P/k/(W*np.mean(w**2))/F*2
        f=np.fft.rfftfreq(F,1/sr)
    else:
        w=np.hanning(N); F=max(16384,1<<int(np.ceil(np.log2(N)))); X=np.fft.rfft(seg*w,F); P=np.abs(X)**2/(N*np.mean(w**2))/F*2; f=np.fft.rfftfreq(F,1/sr)
    out=np.empty(27)
    for b in range(27):
        m=(f>=EDGES[b])&(f<EDGES[b+1]); out[b]=10*np.log10(P[m].sum()+1e-15)
    return out
def features(y,sr):
    seg=[bands(y[int(a*sr):int(b*sr)],sr) for a,b in SEGS]
    env=[]
    for t in ENVT:
        h=max(int(sr*t*0.35),24); c=int(t*sr); s=y[max(0,c-h):c+h]
        env.append(10*np.log10(np.mean(s**2)+1e-15))
    lev=[10*np.log10(np.mean(y[int(a*sr):int(b*sr)]**2)+1e-15) for a,b in SEGS]
    return dict(A=seg[0].tolist(),B=seg[1].tolist(),C=seg[2].tolist(),env=env,lev=lev)
def rec_set(folder,gain_db):
    out={}
    for f in glob.glob(os.path.join(folder,'*.wav')):
        b=os.path.basename(f); m=re.match(r'([PC])(\d+) (\S+) ',b)
        if not m: continue
        num=int(m.group(2))+(112 if m.group(1)=='C' else 0); note=note_name_to_num(m.group(3))
        x,sr,loop,root=read_wav(f); x=x*10**(gain_db/20)
        y=unroll(x,loop,1.0,int(DUR*sr)); ft=features(y,sr); ft['loop']=loop is not None; out.setdefault(num,{})[note]=ft
    return out
def rom_set(folder,gain_db=0.0):
    zones={}
    for f in glob.glob(os.path.join(folder,'*.wav')):
        b=os.path.basename(f); m=re.match(r'(c?)(\d+) ',b)
        if not m: continue
        num=int(m.group(2))+(112 if m.group(1) else 0)
        x,sr,loop,root=read_wav(f); zones.setdefault(num,[]).append((root,x*10**(gain_db/20),sr,loop))
    out={}
    for num,zs in zones.items():
        zs.sort(key=lambda z:z[0]); roots=[z[0] for z in zs]
        for n in NOTES:
            k=0
            for i in range(len(zs)):
                lo=0 if i==0 else (roots[i-1]+roots[i])//2+1
                hi=127 if i==len(zs)-1 else (roots[i]+roots[i+1])//2
                if lo<=n<=hi: k=i
            root,x,sr,loop=zs[k]
            # play at 48k output like the recordings: step = 2^((n-root)/12) * sr/48000
            step=2**((n-root)/12)*sr/48000
            y=unroll(x,loop,step,int(DUR*48000)); out.setdefault(num,{})[n]=features(y,48000)
    return out

ALPHA=[chr(c) for c in range(35,127) if c!=92]   # 91 symbols: 0 dB .. -90 dB
def enc(v): return ALPHA[int(min(90,max(0,round(-v))))]
HEADER="// Evenkeel - generated by tools/analysis/wave_targets.py: the broad character of each of the original synth's waves,\n// measured on recordings of it, which Evenkeel's wave ROM is shaped towards (WaveShape.cpp). Not the waves themselves:\n// for each wave and 12 notes (F#0 to C6), the level in 27 third-octave bands (40 Hz to 16 kHz) over the first 40 ms,\n// 40-250 ms and 250 ms-1.5 s of a held note, and the overall level at 10 moments from 2 ms to 1.28 s. One character a\n// value, in whole dB from 0 ('#') down to -90 ('~'), skipping the backslash; last, 'L' if the wave holds on (a sustain\n// loop) at that note, '-' if it dies away by itself.\n"
def write_inc(R,out):
    lines=[]
    for k in sorted(R):
        for n in sorted(R[k]):
            f=R[k][n]; s=''.join(enc(v) for v in f['A']+f['B']+f['C']+f['env'])+('L' if f['loop'] else '-')
            assert len(s)==92 and '"' not in s and '\\' not in s
            lines.append('    { %3d, %2d, "%s" },' % (k,n,s))
    open(out,'w').write(HEADER.replace('tools/analysis/wave_targets.py','tools/analysis/wave_targets.py')+'static const TargetRow kTargetRows[] = {\n'+'\n'.join(lines)+'\n};\n')
    return len(lines)
if __name__=='__main__':
    ap=argparse.ArgumentParser(); ap.add_argument('folder'); ap.add_argument('--gain',type=float,default=None)
    ap.add_argument('--rom',action='store_true'); ap.add_argument('--out',default=os.path.join(os.path.dirname(__file__),'..','..','core','WaveTargets.inc'))
    ap.add_argument('--json'); a=ap.parse_args()
    if a.rom: d=rom_set(a.folder,a.gain if a.gain is not None else 10.2)
    else: d=rec_set(a.folder,a.gain if a.gain is not None else 4.2)
    if a.json: json.dump({str(k):{str(n):v for n,v in d[k].items()} for k in d},open(a.json,'w'))
    if not a.rom and not a.json or (not a.rom and a.out): print(write_inc(d,a.out),'rows written to',a.out)
    print(len(d),'waves measured')
