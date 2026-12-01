import sys, glob
from PIL import Image
fs=sorted(glob.glob(sys.argv[1]+'/shot_*.ppm'))[-int(sys.argv[3]) if len(sys.argv)>3 else 0:]
cols=3; tw,th=360,240
ims=[Image.open(f).resize((tw,th)) for f in fs]
rows=(len(ims)+cols-1)//cols
sheet=Image.new('RGB',(tw*cols,th*rows))
for i,im in enumerate(ims): sheet.paste(im,((i%cols)*tw,(i//cols)*th))
sheet.save(sys.argv[2]); print(len(ims),'frames')
