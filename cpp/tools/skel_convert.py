import json, struct, sys, math, os

def load_glb(path):
    d = open(path,'rb').read()
    off = 12; js = None; buf = None
    while off < len(d):
        clen, ctype = struct.unpack('<II', d[off:off+8]); off += 8
        if ctype == 0x4E4F534A: js = json.loads(d[off:off+clen])
        else: buf = d[off:off+clen]
        off += clen
    return js, buf

CT = {5120:('b',1),5121:('B',1),5122:('h',2),5123:('H',2),5125:('I',4),5126:('f',4)}
NC = {'SCALAR':1,'VEC2':2,'VEC3':3,'VEC4':4,'MAT4':16}

def read_acc(js, buf, idx):
    a = js['accessors'][idx]
    bv = js['bufferViews'][a['bufferView']]
    base = bv.get('byteOffset',0) + a.get('byteOffset',0)
    fmt, sz = CT[a['componentType']]
    n = NC[a['type']]
    stride = bv.get('byteStride') or sz*n
    out = []
    for i in range(a['count']):
        o = base + i*stride
        out.append(struct.unpack_from('<'+fmt*n, buf, o))
    return out

def mat_mul(a,b):
    r=[0.0]*16
    for c in range(4):
        for rr in range(4):
            r[c*4+rr]=sum(a[k*4+rr]*b[c*4+k] for k in range(4))
    return r

def trs(t,q,s):
    x,y,z,w=q
    xx,yy,zz=x*x,y*y,z*z; xy,xz,yz=x*y,x*z,y*z; wx,wy,wz=w*x,w*y,w*z
    m=[0.0]*16
    m[0]=(1-2*(yy+zz))*s[0]; m[1]=(2*(xy+wz))*s[0]; m[2]=(2*(xz-wy))*s[0]
    m[4]=(2*(xy-wz))*s[1]; m[5]=(1-2*(xx+zz))*s[1]; m[6]=(2*(yz+wx))*s[1]
    m[8]=(2*(xz+wy))*s[2]; m[9]=(2*(yz-wx))*s[2]; m[10]=(1-2*(xx+yy))*s[2]
    m[12],m[13],m[14]=t; m[15]=1.0
    return m

def node_local(n):
    if 'matrix' in n: return list(n['matrix'])
    t=n.get('translation',[0,0,0]); q=n.get('rotation',[0,0,0,1]); s=n.get('scale',[1,1,1])
    return trs(t,q,s)

def srgb(c):
    if c <= 0.0031308: return c * 12.92
    return 1.055 * (c ** (1.0/2.4)) - 0.055

def main(src, dst, char, anims, fps=24):
    js, buf = load_glb(src)
    # hierarchy
    nodes = js['nodes']
    parent = {}
    for i,n in enumerate(nodes):
        for c in n.get('children',[]): parent[c]=i
    def global_mat(i):
        m = node_local(nodes[i])
        while i in parent:
            i = parent[i]
            m = mat_mul(node_local(nodes[i]), m)
        return m
    skin = js['skins'][0]
    joints = skin['joints']
    ibm = read_acc(js, buf, skin['inverseBindMatrices'])
    # mesh: merge all primitives
    verts=[]; idxs=[]; base=0
    mn=[9e9]*3; mx=[-9e9]*3
    for m in js['meshes']:
        for p in m['primitives']:
            at = p['attributes']
            mi = p.get('material')
            col = (1.0, 1.0, 1.0)
            if mi is not None:
                bcf = js['materials'][mi].get('pbrMetallicRoughness', {}).get('baseColorFactor', [1,1,1,1])
                col = (srgb(bcf[0]), srgb(bcf[1]), srgb(bcf[2]))
            pos = read_acc(js, buf, at['POSITION'])
            nrm = read_acc(js, buf, at['NORMAL'])
            uv  = read_acc(js, buf, at['TEXCOORD_0']) if 'TEXCOORD_0' in at else [(0.0,0.0)] * len(pos)
            if 'JOINTS_0' in at:
                jt  = read_acc(js, buf, at['JOINTS_0'])
                wt  = read_acc(js, buf, at['WEIGHTS_0'])
            else:
                # rigid part (the helmet): weld it to the head joint
                hi = next((k for k, jn in enumerate(joints) if nodes[jn].get('name') == 'head'), 0)
                jt = [(hi,0,0,0)] * len(pos)
                wt = [(1.0,0.0,0.0,0.0)] * len(pos)
            ind = read_acc(js, buf, p['indices'])
            for i in range(len(pos)):
                verts.append((pos[i], nrm[i], uv[i], jt[i], wt[i], col))
                for k in range(3):
                    mn[k]=min(mn[k],pos[i][k]); mx[k]=max(mx[k],pos[i][k])
            for t in ind: idxs.append(t[0]+base)
            base += len(pos)
    # animations -> sampled joint matrices
    out_anims=[]
    for name in anims:
        anim = next((a for a in js['animations'] if a['name'] == name or a['name'].split('|')[-1] == name), None)
        assert anim is not None, name
        # per node channels
        chans={}
        dur=0.0
        for ch in anim['channels']:
            s = anim['samplers'][ch['sampler']]
            t = read_acc(js, buf, s['input']); v = read_acc(js, buf, s['output'])
            dur=max(dur,t[-1][0])
            chans.setdefault(ch['target']['node'],{})[ch['target']['path']] = (t,v)
        frames = max(2, int(round(dur*fps))+1)
        mats=[]
        for f in range(frames):
            tt = min(dur, f/float(fps))
            # local transform per node
            loc={}
            for i,n in enumerate(nodes):
                if i in chans:
                    c=chans[i]
                    def sample(key, default):
                        if key not in c: return default
                        t,v=c[key]
                        # linear search / lerp
                        if tt<=t[0][0]: return list(v[0])
                        if tt>=t[-1][0]: return list(v[-1])
                        for k in range(len(t)-1):
                            if t[k][0]<=tt<=t[k+1][0]:
                                a=(tt-t[k][0])/max(1e-9,(t[k+1][0]-t[k][0]))
                                return [v[k][j]+(v[k+1][j]-v[k][j])*a for j in range(len(v[k]))]
                        return list(v[-1])
                    t_=sample('translation', n.get('translation',[0,0,0]))
                    q_=sample('rotation', n.get('rotation',[0,0,0,1]))
                    s_=sample('scale', n.get('scale',[1,1,1]))
                    qn=math.sqrt(sum(x*x for x in q_)) or 1.0
                    q_=[x/qn for x in q_]
                    loc[i]=trs(t_,q_,s_)
                else:
                    loc[i]=node_local(n)
            def gm(i):
                m=loc[i]
                while i in parent:
                    i=parent[i]
                    m=mat_mul(loc[i],m)
                return m
            gmemo={}
            for ji,jn in enumerate(joints):
                g=gm(jn)
                gmemo[ji]=mat_mul(g, list(ibm[ji]))
            mats.append([gmemo[ji] for ji in range(len(joints))])
        out_anims.append((name, fps, mats))
        print('anim', name, 'dur %.2f' % dur, 'frames', len(mats))
    # write
    with open(dst,'wb') as f:
        f.write(b'MSKL'); f.write(struct.pack('<IIIII', 2, len(joints), len(verts), len(idxs), len(out_anims)))
        f.write(struct.pack('<I', fps))
        for name,_,_ in out_anims:
            f.write(name.encode()[:31].ljust(32,b'\0'))
        for name,f_,m in out_anims:
            f.write(struct.pack('<I', len(m)))
        # bind pose = rest hierarchy * ibm
        for ji,jn in enumerate(joints):
            f.write(struct.pack('<16f', *mat_mul(global_mat(jn), list(ibm[ji]))))
        for name,_,m in out_anims:
            for frame in m:
                for jm in frame:
                    f.write(struct.pack('<16f', *jm))
        for pos,nrm,uv,jt,wt,col in verts:
            f.write(struct.pack('<3f',*pos)); f.write(struct.pack('<3f',*nrm)); f.write(struct.pack('<2f',*uv))
            f.write(struct.pack('<4B',*[min(255,int(x)) for x in jt])); f.write(struct.pack('<4B',*[min(255,int(round(x*255))) for x in wt]))
            f.write(struct.pack('<3B',*[max(0,min(255,int(round(c*255)))) for c in col])); f.write(b'\0')
        for i in idxs: f.write(struct.pack('<I', i))
    # texture
    png = b''
    if js.get('images'):
        im = js['images'][0]
        bv = js['bufferViews'][im['bufferView']]
        png = buf[bv.get('byteOffset',0):bv.get('byteOffset',0)+bv['byteLength']]
        open(os.path.splitext(dst)[0]+'.png','wb').write(png)
    print('verts',len(verts),'tris',len(idxs)//3,'joints',len(joints))
    print('bounds', [round(v,3) for v in mn], [round(v,3) for v in mx])
    print('wrote', dst, os.path.getsize(dst), 'bytes; png', len(png))

if __name__=='__main__':
    names = sys.argv[4].split(',') if len(sys.argv) > 4 else ['Idle','Walking_A','Running_A']
    main(sys.argv[1], sys.argv[2], sys.argv[3], names)
