# lines that are pixel-exact copies of an earlier line of the picture while the line between them is not: a line buffer that was not drawn again
import glob,sys
from PIL import Image
import numpy as np
for d in sys.argv[1:]:
    t=0; out=[]
    for p in sorted(glob.glob(d+'/shots/*.png')):
        a=np.asarray(Image.open(p).convert('RGB')).astype(int); n=[]
        for r in range(4,len(a)-1):
            if (a[r]==a[r-2]).all() and np.abs(a[r]-a[r-1]).mean()>1.0 and np.abs(a[r+1]-a[r-1]).mean()<np.abs(a[r]-a[r-1]).mean(): n.append(r)
        t+=len(n)
        if n: out.append('%s: %d (%d-%d)'%(p[-17:-11],len(n),n[0],n[-1]))
    print(d,len(glob.glob(d+'/shots/*.png')),'pictures,',t,'stale lines;',', '.join(out))
