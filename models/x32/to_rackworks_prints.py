"""The printed faces for RackWorks: deck, pod, rear, and the display glass with its three meters unlit."""
import os
H=os.path.dirname(os.path.abspath(__file__));OUT=os.path.join(H,'../../Rackworks/tools/sources')
MY=lambda k:800-k*30.2     # the same rows as to_rackworks.py
# ---------- prints ----------
from PIL import Image,ImageDraw,ImageFont
for n,w in(('deck',4096),('rear',3072),('pod',1536)):
    a=Image.open(H+'/textures/%s.png'%n).convert('RGB');a.resize((w,round(a.height*w/a.width)),Image.LANCZOS).save(OUT+'/x32_%s.png'%n,optimize=True)
a=Image.new('RGB',(2048,886),'#030304');g=ImageDraw.Draw(a);ft=ImageFont.truetype('/usr/share/fonts/noto/NotoSans-Bold.ttf',25)
for px in(1660,1820,1920):
    for k in range(24):g.rounded_rectangle([px-25,MY(k)-9,px+25,MY(k)+9],4,fill='#14201a')
for k,s in((23,'CLIP'),(22,'-1'),(20,'-3'),(17,'-6'),(14,'-12'),(12,'-18'),(10,'-24'),(8,'-30'),(6,'-36'),(4,'-42'),(2,'-48'),(0,'-54')):g.text((1740,MY(k)),s,font=ft,fill='#d8d8d8',anchor='mm')
for px,s in((1660,'M/C'),(1820,'L'),(1920,'R')):g.text((px,836),s,font=ft,fill='#d8d8d8',anchor='mm')
g.text((1660,863),'SOLO',font=ft,fill='#d8d8d8',anchor='mm');a.save(OUT+'/x32_glass.png',optimize=True)
