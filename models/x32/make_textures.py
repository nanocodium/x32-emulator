from PIL import Image,ImageDraw,ImageFont
import math,random,os
from layout import *
D=os.path.dirname(os.path.abspath(__file__))+'/textures/'
F='/usr/share/fonts/noto/NotoSans-%s.ttf'
_c={}
def font(s,w='SemiBold'):
    w={'SemiBold':'Bold','Medium':'Bold'}.get(w,w)
    k=(round(s),w)
    if k not in _c:_c[k]=ImageFont.truetype(F%w,k[0])
    return _c[k]
class Cv:
    def __init__(s,x0,y0,x1,y1,k,bg):
        s.o=(x0,y0);s.k=k;s.im=Image.new('RGB',(round((x1-x0)*k),round((y1-y0)*k)),bg);s.d=ImageDraw.Draw(s.im)
    def p(s,x,y):return((x-s.o[0])*s.k,(y-s.o[1])*s.k)
    def T(s,x,y,t,z=8.6,c='#dedcd8',a='mm',w='SemiBold'):
        s.d.text(s.p(x,y),t,font=font(z*s.k,w),fill=c,anchor=a,align='center') if '\n' not in t else [s.T(x,y+(i-(t.count('\n'))/2)*z*.95,q,z,c,a,w) for i,q in enumerate(t.split('\n'))]
    def R(s,x0,y0,x1,y1,r=0,f=None,o=None,w=1):
        s.d.rounded_rectangle([*s.p(x0,y0),*s.p(x1,y1)],r*s.k,fill=f,outline=o,width=max(1,round(w*s.k)))
    def L(s,pts,c='#8d8a86',w=1.2): s.d.line([s.p(*q) for q in pts],fill=c,width=max(1,round(w*s.k)),joint='curve')
    def C(s,x,y,r,f=None,o=None,w=1):
        a=s.p(x-r,y-r);e=s.p(x+r,y+r);s.d.ellipse([*a,*e],fill=f,outline=o,width=max(1,round(w*s.k)))
GREY='#454240';DK='#1b1a1a';W='#dedcd8';DIM='#8d8a86'
# ---------------- deck ----------------
U0,U1,V0,V1=xu(43),xu(857),dv(496/math.cos(math.radians(15))),dv(31.9/math.cos(math.radians(15)))
c=Cv(U0,V0,U1,V1,4.4,GREY)
for q in [(137,151,413,291),(137,298,272,438),(279,298,413,438),(421,151,730,438),(737,151,889,438),(897,151,1013,438),(897,V0+1,1013,144),(1664,V0+1,1766,438),(1774,V0+1,1877,438),(1589,463,1877,538),(1589,545,1877,856),(1589,864,1709,1048),(141,463,182,1048),(1042,463,1083,1048),(1520,463,1582,1048)]: c.R(*q,8,DK)
c.R(266,330,286,400,0,DK)
for grp in(CH,DCA):
    for i,u in enumerate(grp):
        c.R(u-25.6,463,u+25.6,1048,8,DK) if i%2 else c.R(u-25.6,463,u+25.6,1048,8,None,'#77736e',.9)
# badge (logo, X32, powered by): shapes traced from the reference top view, whose pixels are (u,v)
def badge():
    from PIL import ImageFilter
    im=Image.open(os.path.dirname(D[:-1])+'/../../reference/X32_top_official.png').convert('RGBA').convert('L');k=c.k
    for (a,b_,e,f),hi,col in (((152,68,256,146),238,'#efede9'),((448,82,584,134),238,'#efede9'),((586,96,704,116),140,'#8f8b87')):
        q=im.crop((a-4,b_-4,e+4,f+4));bg=sorted(q.getdata())[len(list(q.getdata()))//3]
        m=q.resize((round(q.width*k*2),round(q.height*k*2)),Image.BICUBIC).filter(ImageFilter.GaussianBlur(k*.35))
        mid=bg+(hi-bg)*.47;w=(hi-bg)*.10
        m=m.point(lambda x:max(0,min(255,round(255*((x-mid)/(2*w)+.5))))).resize((round(q.width*k),round(q.height*k)),Image.LANCZOS)
        x,y=c.p(a-4,b_-4);c.im.paste(Image.new('RGB',m.size,col),(round(x),round(y)),m)
badge()
for u,v,t in [(275,158,'CONFIG / PREAMP'),(204,306,'GATE'),(346,306,'DYNAMICS'),(575,158,'EQUALIZER'),(813,158,'BUS SENDS'),(954,158,'MAIN BUS'),(960,75,'USB RECORDER'),(1715,77,'MONITOR'),(1825,144,'TALKBACK'),(1733,470,'SCENES'),(1733,552,'ASSIGN'),(1649,871,'MUTE GROUPS')]: c.T(u,v,t,9.6,W,'mm','Bold')
for u,v,t in [(204,238,'GAIN'),(346,238,'FREQUENCY'),(275,247,'LEVEL / dB'),(177,284,'48V'),(231,284,'Ø'),(346,284,'LOW CUT'),(204,385,'THRESHOLD'),(346,385,'THRESHOLD'),(276,393,'GR / dB'),(204,431,'GATE / DUCKER'),(346,431,'COMP / EXP'),(552,238,'Q'),(606,324,'FREQ'),(516,385,'GAIN'),(516,431,'EQUALIZER'),(522,264,'MODE'),(954,238,'LEVEL'),(954,284,'MONO BUS'),(954,371,'PAN / BAL'),(954,417,'STEREO BUS'),
 (1715,216,'MONITOR LEVEL'),(1715,306,'PHONES LEVEL\n(JACKS IN SIDE CAPS)'),(1715,367,'MONO'),(1715,417,'DIM'),(1825,219,'EXT MIC'),(1825,303,'TALK LEVEL'),(1825,367,'TALK A'),(1825,417,'TALK B'),(1863,83,'LAMP'),(1864,104,'12 V\n5 W'),
 (1629,526,'PREV'),(1678,526,'NEXT'),(1733,526,'UNDO'),(1802,526,'GO'),(1627,804,'SET'),(1663,827,'A'),(1733,827,'B'),(1801,827,'C'),(161,521,'DAW\nREMOTE'),(1062,521,'SENDS\nON FADER'),
 (161,739,'CH 1-16'),(161,796,'CH 17-32'),(161,855,'AUX IN / USB\nFX RETURNS'),(161,908,'BUS MASTER'),(1062,743,'GROUP\nDCA 1-8'),(1062,796,'BUS 1-8'),(1062,852,'BUS 9-16'),(1062,912,'MATRIX 1-6\nMAIN C'),(957,96,'DATA /\nAUDIO'),(934,133,'ACCESS'),(1551,583,'CLEAR SOLO')]:
    c.T(u,v,t,7.2)
for v,t in((227,'HIGH'),(277,'HIGH\nMID'),(327,'LOW\nMID'),(376,'LOW')): c.T(704,v,t,7.2,W,'lm')
c.T(655,252,'HIGH 2',7.2);c.T(655,351,'LOW 2',7.2)
for a,z in((227,277),(327,376)): c.L([(668,a),(656,a),(656,a+17)]);c.L([(656,z-17),(656,z),(668,z)])
c.L([(425,202),(485,202),(485,250)]);c.L([(425,326),(485,326),(485,278)]);c.L([(500,250),(500,202),(522,202)]);c.L([(582,202),(606,202),(606,256)]);c.L([(500,278),(500,300),(516,312),(516,318)]);c.L([(546,349),(606,349),(606,330)])
c.R(445,214,463,315,3,'#0c0c0c')
for _,t,v,q in EQ:     # unlit: the mod lights the curve in use over it
    c.T(431,v,t,6.8);c.L([(EQU+(x-.5)*EQW,v+(y-.5)*EQH) for x,y in q],'#4b2a24',1.5)
for i in range(4): c.T(811,(202,268,335,402)[i],str(i+1),7.6);c.T(863,(227,277,326,376)[i],('1-4','5-8','9-12','13-16')[i],7.2,W,'lm')
for i,t in enumerate(('CLIP','-3','-6','-9','-12','-18','-30','SIG')): c.T(293,173+i*8.3,t,6.2)
for i,t in enumerate(('COMP','2','4','6','10','18','30','GATE')): c.T(293 if i<7 else 257,320+i*8.3,t,6.2)
for u,v,c2,s in B:
    if s=='S': c.R(u-11,v-22,u+11,v-12.5,3,'#59686c');c.T(u,v-17.4,'VIEW',6.4,'#15181a')
for (u,v),ts in {(346,202):('35','55','90','140','230'),(606,287):('40','120','340','1k','3k3','10k')}.items():
    for i,t in enumerate(ts):
        a=math.radians(225-270*i/(len(ts)-1));c.T(u+37*math.cos(a),v-35*math.sin(a),t,5.8,DIM)
for u,v,_ in POTS:
    for i in range(11):
        a=math.radians(225-27*i);c.C(u+25*math.cos(a),v-25*math.sin(a),1.2,W)
    c.T(u-16,v+26,'MIN',5.6);c.T(u+16,v+26,'MAX',5.6)
c.R(1780,484,1824,520,3,None,W,1)
c.L([(1640,804),(1650,804)]);c.L([(1674,804),(1721,804)]);c.L([(1745,804),(1790,804)])
for i,u in enumerate(A4):
    c.T(u,627,str(i+1),7.2);c.T(u,725,str(i+5),7.2);c.T(u,774,str(i+9),7.2);c.T(u-27,653,'%d\n%d\n%d'%(i+1,i+5,i+9),6)
for i in range(6): c.T((1623,1674)[i%2],(927,971,1017)[i//2],str(i+1),7.2)
def phones(u,v,s):
    c.d.arc([*c.p(u-7,v-8),*c.p(u+7,v+8)],180,360,fill=W,width=6)
    c.R(u-8.5,v,u-4.5,v+7,1.5,W);c.R(u+4.5,v,u+8.5,v+7,1.5,W);c.d.polygon([c.p(u+s*18,v),c.p(u+s*12,v-4),c.p(u+s*12,v+4)],fill=W)
phones(161,451,-1);phones(1859,451,1)
for n,u in STRIPS:
    c.T(u,504,'SELECT',6.8);c.T(u,629,'SOLO',6.8);c.T(u,725,'MUTE',6.8)
    if n!='MAIN':
        for i,t in enumerate(('COMP','CLIP','-6','-12','-18','-30','-60','GATE' if n[0]=='C' else 'PRE')): c.T(u+15,(518,530,537,544,551,558,565,576)[i],t,5.6)
    else: c.T(u+15,518,'COMP',5.6)
    # fader scale: 100 mm travel
    marks=[(778,'10'),(805,'5'),(833,'0'),(861,'-5'),(888,'-10'),(916,'-20'),(944,'-30'),(958,'-40'),(972,'-50'),(985,'-60'),(999,'-∞')]
    for v,t in marks:
        if t!='-∞': c.T(u-18,v,t,5.6)
        else:
            c.C(u-19.6,v,1.7,None,W,.6);c.C(u-16.4,v,1.7,None,W,.6)
    v=778
    while v<1000:
        l=13 if int(round((v-778)/5.525))%5==0 else 9
        c.L([(u-13.5,v),(u-13.5+l*.6,v)],'#b9b6b1',.7);c.L([(u+13.5-l*.6+3,v),(u+16,v)],'#b9b6b1',.7);v+=5.525
    c.R(u-15.5,808,u+15.5,832,4,None,W,.8);c.R(u-15.5,834,u+15.5,858,4,None,W,.8)
    c.R(u-3.4,SLOT[0]-2,u+3.4,SLOT[1]+2,3,'#0a0a0a')
c.R(1535,1031,1567,1044,3,'#59686c');c.T(1551,1037.2,'MAIN',8.4,'#15181a','mm','Bold')
c.im.save(D+'deck.png',optimize=True)
# ---------------- rear (viewed from behind, 0.45mm/unit) ----------------
X0,X1=(900-857)/.45,(900-43)/.45;Y0,Y1=443-(159-15)/.45,443
r=Cv(X0,Y0,X1,Y1,3.6,'#3f3b38')
def box(x0,y0,x1,y1,t=None,h=12):
    r.R(x0,y0,x1,y1,5,None,W,1.1)
    if t: r.R(x0,y0,x1,y0+h,4,W);r.T((x0+x1)/2,y0+h/2,t,9,'#222','mm','Bold')
r.L([(X0,151),(X1,151)],'#171615',1.6);r.L([(X0,152.6),(X1,152.6)],'#5d5854',.6)
box(131,163,341,253,'MONITOR / CONTROL ROOM OUT');r.T(213,186,'R');r.T(272,186,'L');r.T(330,192,'L');r.T(330,235,'R');r.T(307,213,'BAL / UNBAL',5.6)
r.R(347,163,815,333,5,None,W,1.1)
for i in range(8):
    x=377.6+58.1*i
    for y,n in((163,8-i),(250,16-i)): r.R(x-25,y,x+25,y+12,4,W);r.T(x,y+6,'OUT %d'%n,8.4,'#222','mm','Bold')
for x,t in((377.6,'(MAIN RIGHT)'),(435.7,'(MAIN LEFT)')): r.T(x,267,t,5.2)
for x,y in((580,180),(580,267)): r.T(x,y,'PIN 2 = HOT / PIN 3 = COLD',5)
r.R(854,163,1834,333,5,None,W,1.1)
for i in range(16):
    x=(886.5+57.9*i) if i<8 else 1395.5+57.9*(i-8)
    for y,n in((163,16-i),(250,32-i)): r.R(x-25,y,x+25,y+12,4,None,W,.9);r.T(x,y+6,'IN %d'%n,8.2)
r.T(519,351,'SLOT',8.4);box(714,338,826,433,'REMOTE CONTROL');r.T(736,366,'USB',6.8);r.T(787,366,'ETHERNET',6.8)
box(829,338,944,433,'MIDI');r.T(858,366,'IN',6.8);r.T(914,366,'OUT',6.8);box(950,338,1022,433,'AES/EBU OUT');box(1026,338,1073,433);r.R(1026,338,1073,350,4,W);r.T(1049.5,344,'ULTRANET',8,'#222','mm','Bold');r.T(1049.5,369,'PERSONAL\nMONITORING',5.8)
box(1077,338,1195,433,'B  —  AES50  —  A')
box(1356,338,1834,433);r.R(1356,387,1404,433,5,W);r.L([(1356,386),(1834,386)],W,1.1);r.T(1380,363,'AUX IN',8.6);r.T(1380,411,'AUX OUT',8.6,'#222')
for x,n in zip((1428,1569,1627,1685,1743,1801),(6,5,4,3,2,1)):
    for y in(348,425): r.R(x+15,y-5,x+26,y+5,2,None,W,.8);r.T(x+20.5,y,str(n),7)
for y in(371,402): r.T(1462,y,'R',6.4);r.T(1533,y,'L',6.4)
r.im.save(D+'rear.png',optimize=True)
# ---------------- pod ---------------- (CAD top-view px)
p=Cv(928,100,1527,465,5,'#161616')
p.R(978,152,1415,349,7,'#050506')
for x in(1016,1069,1122,1176,1229,1282): p.L([(x,352),(x,377)],'#77736e',.8)
p.T(1343,392,'LAYER',8.4);p.T(1449,373,'PAGE SELECT',8.4);p.T(1432,411,'NO',7.4);p.T(1467,411,'YES',7.4);p.T(990,443,'MIC',7.4)
p.im.save(D+'pod.png',optimize=True)
# ---------------- displays (emissive atlas) ---------------- original UI artwork
a=Image.new('RGB',(2048,1536),'#000');g=ImageDraw.Draw(a)
def t(x,y,s,z,c='#dfe8ee',an='mm',w='SemiBold'): g.text((x,y),s,font=font(z,w),fill=c,anchor=an)
SW=1500;H=880
g.rectangle([0,0,SW,H],fill='#0e1b26');g.rectangle([0,0,SW,92],fill='#16324a')
t(30,46,'CH 04',50,'#fff','lm','Bold');t(220,46,'Lead Vox',42,'#9fd0ee','lm');t(SW-30,46,'20:14',44,'#ffc24a','rm');t(930,46,'Scene 07  Evening set',32,'#c3d3de')
tabs=['home','config','gate','dyn','eq','sends','main']
for i,s in enumerate(tabs):
    x=12+i*212;g.rounded_rectangle([x,104,x+204,158],10,fill='#2f7fae' if s=='eq' else '#1d3a4f');t(x+102,130,s,32,'#fff' if s=='eq' else '#9db4c3')
g.rectangle([20,176,1100,690],fill='#07111a',outline='#2c5068',width=3)
for i in range(1,10): g.line([20+i*108,178,20+i*108,688],fill='#163042',width=2)
for i in range(1,6): g.line([22,176+i*86,1098,176+i*86],fill='#163042' if i!=3 else '#3d6a84',width=2)
def eq(x): return 433-(95*math.exp(-((x-740)/120)**2)-70*math.exp(-((x-380)/70)**2)+55/(1+math.exp(-(x-930)/30))-260*math.exp(-(x-20)/45))
pts=[(x,min(686,eq(x))) for x in range(22,1099,4)]
g.polygon([(22,433)]+pts+[(1098,433)],fill='#12405a');g.line(pts,fill='#5fd0ff',width=7)
random.seed(4)
for i in range(52):
    h=170*math.exp(-((i-20)/17)**2)*random.uniform(.55,1);g.rectangle([28+i*20.6,686-h,28+i*20.6+14,686],fill='#1e6e62')
for x,cc,n in((200,'#e8637a',1),(380,'#f0b440',2),(740,'#62d28b',3),(960,'#a585f0',4)): g.ellipse([x-21,eq(x)-21,x+21,eq(x)+21],fill=cc);t(x,eq(x)-1,str(n),28,'#111','mm','Bold')
for i in range(16):
    y=182+i*32;g.rectangle([1170,y,1480,y+22],fill='#132a3a');w=random.uniform(30,290);g.rectangle([1170,y,1170+w,y+22],fill='#d9a93a' if i%4 else '#5fb2d8');t(1140,y+11,str(i+1),22,'#9db4c3')
for i,(l,v,f) in enumerate((('Low cut','82 Hz',.3),('Gain','+4.5 dB',.65),('Freq','2.41 kHz',.6),('Q','1.8',.45),('Type','PEQ',.5),('Level','-3.2 dB',.75))):
    x=10+i*248;g.rounded_rectangle([x,706,x+238,868],12,fill='#1d3a4f');g.arc([x+14,738,x+104,828],135,405,fill='#0b1822',width=13);g.arc([x+14,738,x+104,828],135,135+270*f,fill='#ffc24a',width=13);t(x+170,756,l,28,'#9db4c3');t(x+170,808,v,28,'#fff')
# glass meter block to the right of the LCD
for j,(x,lv,n) in enumerate(((1660,21,'M/C\nSOLO'),(1820,24,'L'),(1920,23,'R'))):
    for i in range(26):
        y=800-i*28;on=i<lv;base='#35e07a' if i<17 else '#ff9d2e' if i<24 else '#ff4433'
        g.rounded_rectangle([x-26,y-9,x+26,y+9],4,fill=base if on else '#14201a')
    for k,s in enumerate(n.split('\n')): t(x,836+k*27,s,26,'#e8e8e8')
for i,s in enumerate(('CLIP','-2','-6','-12','-18','-24','-30','-39','-48','-57')): t(1742,100+i*77.7,s,24,'#e8e8e8')
# scribble strips: 25 channel + 4 assign cells, 8 per row, 256x150
names=['Kick','Snare','Hats','Lead Vox','Bass','Gtr L','Gtr R','Keys','Pad','BV 1','BV 2','Sax','Trumpet','Click','Talk','Playbk','Drums','Band','Vocals','FX','Horns','Keys','Spare','All','Main']
cols=['#2d7fe0']*16+['#8a55e0','#8a55e0','#35b552','#2d7fe0','#35b552','#35b552','#2d7fe0','#2d7fe0','#d8dde2']
for i in range(29):
    x,y=(i%8)*256,890+(i//8)*152
    if i<25:
        k=cols[i];ink='#061018' if i in(24,) else '#f2f7ff';g.rectangle([x,y,x+255,y+149],fill=k)
        lab=('%02d'%(i+1)) if i<16 else ('DCA %d'%(i-15) if i<24 else 'LR')
        t(x+14,y+32,lab,40,ink,'lm','Bold');t(x+128,y+104,names[i],50,ink)
        for q in range(4): g.rectangle([x+190+q*13,y+46-q*8,x+198+q*13,y+48],fill=ink)
    else:
        g.rectangle([x,y,x+255,y+149],fill='#3fc04f')
        for q,s in enumerate((('Delay time','FX1 mute','Tap'),('Verb decay','FX2 mute','Scene +'),('Chorus mix','Dim','Scene -'),('Lamp','Talk','Mute all'))[i-25]): t(x+12,y+28+q*47,s,38,'#04210a','lm')
a.save(D+'display.png',optimize=True)
