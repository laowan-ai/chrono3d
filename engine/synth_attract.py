"""Attract demo audio: 75s original BGM (170BPM battle, section gains)
+ sfx3-style events (laser/boom/gate/blip/jingle) on frame timeline.
Output attract.wav 48k stereo. 16-bit flavour: 32kHz-ish lowpass,
4-bit-ish quantization grit, 48ms feedback echo on sfx bus."""
import numpy as np, wave, pathlib
SR=48000; DUR=75.0; N=int(SR*DUR); rng=np.random.default_rng(11)
buf=np.zeros((N,2)); sfx=np.zeros((N,2))
def env(n,a=0.002,d=0.1):
    e=np.ones(n); na=int(a*SR); nd=int(d*SR)
    if na>0:e[:na]=np.linspace(0,1,na)
    if nd>0 and nd<n:e[-nd:]*=np.linspace(1,0,nd)**1.5
    return e
def tone(freq,dur,w='saw',vol=0.2,slide=0):
    n=int(dur*SR); tt=np.arange(n)/SR
    f=freq*(1+slide*tt/max(dur,1e-6)); ph=np.cumsum(f)/SR
    if w=='saw':s=2*(ph%1)-1
    elif w=='square':s=np.sign(np.sin(2*np.pi*ph))*0.7
    elif w=='tri':s=2*np.abs(2*(ph%1)-1)-1
    else:s=np.sin(2*np.pi*ph)
    if w in('saw','square'):
        k=24; s=np.convolve(s,np.ones(k)/k,mode='same')*2.2
    return s*env(n,0.003,min(0.08,dur*0.4))*vol
def add(b,sig,start,pan=0.0):
    i=int(start*SR); n=min(len(sig),N-i)
    if n<=0 or i<0:return
    l=np.cos((pan+1)*np.pi/4); r=np.sin((pan+1)*np.pi/4)
    b[i:i+n,0]+=sig[:n]*l; b[i:i+n,1]+=sig[:n]*r
# ---- BGM sections: (start,end,gain,drums) frame boundaries/60
sections=[(0,8,0.45,0),(8,15,0.35,0),(15,24,0.5,1),(24,39,1.0,1),
          (39,54,1.0,1),(54,67,1.1,1),(67,73,0.6,0),(73,75,0.45,0)]
def gain_at(t):
    for a,b,g,d in sections:
        if a<=t<b:return g,d
    return 0.4,0
BPM=170; beat=60/BPM; bar=beat*4
roots=[49.0,38.89,46.16,43.65]  # G Eb Bb F
chords=[[196,233.08,293.66],[155.56,196,233.08],[233.08,293.66,349.23],[174.61,220,261.63]]
lead=[(0,440,1),(1,523.25,.5),(1.5,659.25,1.5),(3,587.33,1),(4,523.25,1),(5,440,.5),
      (5.5,392,.5),(6,440,2),(8,349.23,1),(9,440,.5),(9.5,523.25,1.5),(11,493.88,1),
      (12,659.25,1.5),(13.5,587.33,.5),(14,523.25,2),(16,440,1),(17,523.25,.5),
      (17.5,659.25,1.5),(19,880,1),(20,783.99,1),(21,659.25,.5),(21.5,587.33,.5),(22,659.25,2)]
bi=0
while bi*bar<DUR:
    b0=bi*bar; root=roots[bi%4]; ch=chords[bi%4]; g,drums=gain_at(b0)
    if drums:
        for k in range(4):
            add(buf,tone(120,0.16,'sine',0.8*g,slide=-0.75),b0+k*beat)
            if k in(1,3):
                n=int(0.14*SR); nz=np.convolve(rng.standard_normal(n),np.ones(6)/6,mode='same')
                add(buf,nz*env(n,0.001,0.12)*0.45*g,b0+k*beat)
        for k in range(8):
            n=int(0.05*SR); nz=np.diff(np.concatenate([[0],rng.standard_normal(n)]))
            add(buf,nz*env(n,0.001,0.04)*(0.15 if k%2 else 0.24)*g,b0+k*beat/2,pan=0.25 if k%2 else -0.25)
    for k in range(16):
        add(buf,tone(root*2*(2 if k%4==3 else 1),beat/4*0.92,'saw',0.26*g),b0+k*beat/4)
        add(buf,tone(ch[[0,1,2,1][k%4]]*2,beat/4*0.9,'square',0.085*g),b0+k*beat/4,pan=-0.4+0.8*(k%4)/3)
    for st in(0,2.5):
        for f in ch:
            add(buf,tone(f,0.34,'saw',0.09*g),b0+st*beat,pan=-0.3)
            add(buf,tone(f*2,0.22,'tri',0.07*g),b0+st*beat)
    bi+=1
# lead phrases repeating, quieter in menus
phrase=24*beat; start=0.0
while start<DUR:
    for sb,f,db in lead:
        st=start+sb*beat
        if st>=DUR:break
        g,_=gain_at(st)
        sig=tone(f,db*beat*0.95,'saw',0.14*g)+tone(f*2,db*beat*0.95,'tri',0.04*g)
        add(buf,sig,st,pan=0.12); add(buf,sig*0.3,st+0.19,pan=-0.35)
    start+=phrase
# settlement jingle at 67s
for i,f in enumerate([523.25,659.25,783.99,1046.5]):
    add(buf,tone(f,0.5,'square',0.16)+tone(f*2,0.5,'tri',0.06),67.2+i*0.22)
# ---- SFX events on frame timeline
def laser(fr,pan=0):
    add(sfx,tone(1950,0.19,'square',0.20,slide=-0.87),fr/60,pan)
def boom(fr,vol=1.0):
    t0=fr/60
    add(sfx,tone(118,0.9,'sine',0.9*vol,slide=-0.74),t0)
    n=int(1.05*SR); nz=np.convolve(rng.standard_normal(n),np.ones(14)/14,mode='same')
    add(sfx,nz*env(n,0.001,0.9)*0.85*vol,t0)
    for i in range(10):
        add(sfx,tone(300+rng.random()*900,0.12,'tri',0.12*vol,slide=-0.5),t0+0.05+rng.random()*0.5,pan=rng.uniform(-0.7,0.7))
def blip(fr,f=880):
    add(sfx,tone(f,0.09,'square',0.16),fr/60)
def gate(fr):
    for i,f in enumerate([659.25,830.61,987.77,1318.5]):
        add(sfx,tone(f,0.16,'square',0.13),fr/60+i*0.06)
blip(70,660); boom(120,0.5)                      # title logo
for i in range(4): blip(480+i*80,700+i*120)     # select cursor
blip(800,1320)                                   # confirm
for i in range(8): blip(900+i*45,520)            # briefing typewriter
gate(1380)                                       # launch
for fr in range(1440,4020,42):                   # laser bursts in level/boss
    laser(fr,-0.3); laser(fr+14,0.3)
for fr in (1700,2050,2500,2900,3300): boom(fr,0.8)   # enemy kills
for fr in (1800,2200,2700,3100): gate(fr)            # gates
boom(3600,0.9); boom(3880,1.3)                   # boss turret + core
for i in range(12): blip(4020+i*15,990)          # count ticks
blip(4280,1568)                                  # rank
# engine bed during level
n=int(43*SR); tt=np.arange(n)/SR
eng=(np.sin(2*np.pi*(65+18*np.sin(2*np.pi*0.23*tt))*tt)*0.10
     +np.convolve(rng.standard_normal(n),np.ones(40)/40,mode='same')*0.10)
add(sfx,eng,24.0)
# 16-bit flavour: echo + grit on sfx, gentle lowpass overall
d=int(0.048*SR); sfx[d:]+=sfx[:-d]*0.32
mix=buf*0.9+sfx
mix=np.convolve(mix[:,0],np.ones(2)/2,mode='same')[:,None]*np.array([1,0]) \
   +np.convolve(mix[:,1],np.ones(2)/2,mode='same')[:,None]*np.array([0,1])
mix=np.round(mix*24)/24*0.35+mix*0.75          # BRR-ish grit blend
t=np.arange(N)/SR
mix*=np.minimum(1,t/0.2)[:,None]*np.minimum(1,(DUR-t)/0.3)[:,None]
mix=np.tanh(mix*1.1); mix*=0.88/max(np.abs(mix).max(),1e-9)
root=pathlib.Path(__file__).resolve().parent.parent
with wave.open(str(root/'attract.wav'),'wb') as w:
    w.setnchannels(2);w.setsampwidth(2);w.setframerate(SR)
    w.writeframes((np.clip(mix,-1,1)*32767).astype('<i2').tobytes())
print(f"attract.wav {DUR}s rms {np.sqrt((mix**2).mean()):.3f} peak {np.abs(mix).max():.3f}")
