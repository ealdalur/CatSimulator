import sys, os, json, glob, numpy as np, OpenImageIO as oiio
a=sys.argv[sys.argv.index('--')+1:]; ids, audit, lum = a[0], a[1], a[2]
def readpng(p,W,H):
    b=oiio.ImageBuf(p); x=np.asarray(b.get_pixels(oiio.FLOAT))[...,:3]
    lin=np.where(x<=0.04045,x/12.92,((x+0.055)/1.055)**2.4); h,w,_=lin.shape
    return lin[:H*(h//H),:W*(w//W)].reshape(H,h//H,W,w//W,3).mean(axis=(1,3))
for exr in sorted(glob.glob(os.path.join(ids,'*.exr'))):
    shot=os.path.basename(exr)[:-4]
    if not shot.split('_')[2:3] or 'Ext' in shot or 'WinView' in shot or 'Pool' in shot or 'FrontWalk' in shot: continue
    inp=oiio.ImageInput.open(exr); parts=[]; si=0
    while inp.seek_subimage(si,0):
        sp=inp.spec(); parts.append((sp,np.asarray(inp.read_image(si,0,0,sp.nchannels,'float')))); si+=1
    man=None; idm=None
    for sp,px in parts:
        for at in sp.extra_attribs:
            if at.name.endswith('/name') and str(at.value).endswith('CryptoMaterial'): man=json.loads(sp.getattribute(at.name[:-5]+'/manifest'))
    for sp,px in parts:
        ci=[i for i,n in enumerate(sp.channelnames) if 'CryptoMaterial00' in n]
        if ci: idm=px[...,ci[0]].astype(np.float32).view(np.uint32)
    want={int(h,16) for n,h in man.items() if n in ('Wall_OffWhite','Ceiling_Popcorn','Trim_White','Wall_White','Ceiling_White')}
    m=np.isin(idm,list(want)); H,W=idm.shape
    if m.sum()<200: continue
    out=[]
    for d in ('Reference', lum, 'Game/Mode1_PathTracer'):
        p=os.path.join(audit,d,shot+'.png') if not os.path.isabs(d) else os.path.join(d,shot+'.png')
        if not os.path.exists(p): out=None; break
        c=readpng(p,W,H)[m].mean(0); out.append(c)
    if out: print('S %-34s n=%6d  B/R  C %.2f  L %.2f  P %.2f   lum C %.3f L %.3f P %.3f'%(shot[:34],m.sum(),*(o[2]/o[0] for o in out),*(o@[.2126,.7152,.0722] for o in out)))
