import numpy as np, struct, os, sys, wave, json

def read_wav(path):
    data = open(path,'rb').read()
    assert data[:4]==b'RIFF' and data[8:12]==b'WAVE', path
    pos=12; fmt=None; pcm=None
    while pos+8 <= len(data):
        cid=data[pos:pos+4]; sz=struct.unpack('<I',data[pos+4:pos+8])[0]; body=data[pos+8:pos+8+sz]
        if cid==b'fmt ':
            tag,ch,sr,br,align,bits = struct.unpack('<HHIIHH', body[:16])
            fmt=(tag,ch,sr,bits)
        elif cid==b'data':
            pcm=body
        pos += 8+sz+(sz&1)
    tag,ch,sr,bits=fmt
    if tag==3 and bits==32:
        a=np.frombuffer(pcm,dtype='<f4').astype(np.float64)
    elif tag==1 and bits==16:
        a=np.frombuffer(pcm,dtype='<i2').astype(np.float64)/32768.0
    elif tag==1 and bits==32:
        a=np.frombuffer(pcm,dtype='<i4').astype(np.float64)/2147483648.0
    elif tag==0xFFFE:
        raise SystemExit('extensible format not handled: '+path)
    else:
        raise SystemExit('unsupported wav %s tag %d bits %d'%(path,tag,bits))
    if ch>1: a=a.reshape(-1,ch).mean(axis=1)
    return a, sr

def resample(a, sr, target=22050):
    if sr==target: return a
    n=int(round(len(a)*target/sr))
    x=np.linspace(0,len(a)-1,n)
    return np.interp(x, np.arange(len(a)), a)

def onsets(a, sr, min_gap=0.15, rel=0.10):
    hop=max(1,int(sr*0.004))
    n=len(a)//hop
    env=np.abs(a[:n*hop]).reshape(n,hop).max(axis=1)
    # light smoothing
    k=np.ones(3)/3.0
    env=np.convolve(env,k,mode='same')
    thr=max(env.max()*rel, np.percentile(env,60)*1.5)
    above=env>thr
    out=[]; i=0
    gapn=int(min_gap/(hop/sr))
    while i<n:
        if above[i]:
            j=i
            while j<n and (above[j] or (j+1<n and above[j+1])): j+=1
            seg=env[i:j]
            pk=i+int(np.argmax(seg))
            out.append(pk*hop/sr)
            i=j+gapn
        else: i+=1
    return out

def slice_steps(a, sr, times, length, pre=0.02):
    out=[]
    for k,t in enumerate(times):
        s=max(0,int((t-pre)*sr))
        e=min(len(a), s+int(length*sr))
        if k+1<len(times):
            e=min(e, int((times[k+1]-0.012)*sr))
        seg=a[s:e].copy()
        if len(seg)<int(0.05*sr): continue
        fi=int(0.0015*sr); fo=int(0.012*sr)
        if len(seg)>fi+fo:
            seg[:fi]*=np.linspace(0,1,fi)
            seg[-fo:]*=np.linspace(1,0,fo)
        out.append(seg)
    return out

def clip_report(a):
    peak=np.abs(a).max()
    at=np.abs(a)>=peak*0.999
    # longest run of samples pinned at the peak, in ms
    longest=cur=0
    for v in at:
        cur = cur+1 if v else 0
        longest=max(longest,cur)
    return peak, int(at.sum()), longest

def write_wav(path, x, sr=22050):
    y=np.clip(x,-1,1)
    d=(y*32767).astype('<i2').tobytes()
    with wave.open(path,'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr); w.writeframes(d)

def write_bank(path, slices, sr=22050):
    data=b''; idx=[]
    off=0
    for s in slices:
        b=(np.clip(s,-1,1)*32767).astype('<i2').tobytes()
        idx.append((off,len(b)//2)); off+=len(b)//2; data+=b
    with open(path,'wb') as f:
        f.write(b'MZST'); f.write(struct.pack('<IIII',1,sr,len(slices),0))
        for o,l in idx: f.write(struct.pack('<II',o,l))
        f.write(data)
    return os.path.getsize(path)

JOBS=[('crouch','/downloads/crouch-6c25f3ef.wav',0.50,0.40,0.88),
      ('run','/downloads/run-ad5eba2d.wav',0.28,0.18,0.90),
      ('walk','/downloads/walk-7df1eae4.wav',0.32,0.15,0.88)]
os.makedirs('/downloads/slices',exist_ok=True)
report={}
for name,path,length,min_gap,target in JOBS:
    a,sr=read_wav(path)
    peak,nclip,run=clip_report(a)
    m=resample(a,sr)
    on=onsets(m,22050,min_gap=min_gap)
    segs=slice_steps(m,22050,on,length)
    # normalise every slice to the same peak so no single take jumps out
    norm=[]
    for s in segs:
        p=np.abs(s).max()
        norm.append(s*(target/p) if p>1e-6 else s)
    for i,s in enumerate(norm): write_wav('/downloads/slices/%s-%02d.wav'%(name,i+1),s)
    size=write_bank('/tmp/footsteps/ahmed-%s.bin'%name, norm)
    report[name]={'source_hz':sr,'source_peak':round(float(peak),3),'clipped_samples':nclip,
                  'longest_pinned_run_ms':round(run/ sr*1000,1),
                  'onsets':len(on),'slices':len(norm),'slice_len_s':length,
                  'cadence_steps_per_s':round(len(on)/(len(a)/sr),2),
                  'bank_bytes':size,'target_peak':target}
print(json.dumps(report,indent=1))
