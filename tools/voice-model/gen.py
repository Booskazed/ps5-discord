#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Turns the noise removal network, Ceva's DPDFNet (Apache-2.0), into C and its number files.

  gen.py dpdfnet8_48khz_hr.onnx OUT    writes OUT/net8.c, OUT/weights.d8.bin and OUT/init.d8.bin

The input is onnx/dpdfnet8_48khz_hr.onnx of https://huggingface.co/Ceva-IP/DPDFNet at dd6818d0,
SHA-256 7b3afbb260a08fe9af3d16e3bda992971be1e7e951d1dee7c2d235f5c43f5631. Needs numpy, onnx and
onnxruntime. net8.c belongs in src/nn; tools/deps.sh has the checksums of the number files.
All sizes are fixed: operations that only move data become tables, the rest calls src/nn/kernels.h."""
import hashlib,onnx,onnxruntime as ort,numpy as np,sys
from onnx import numpy_helper as nh
assert hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest()=='7b3afbb260a08fe9af3d16e3bda992971be1e7e951d1dee7c2d235f5c43f5631'
g=onnx.load(sys.argv[1]); G=g.graph; out=sys.argv[2]
have={o.name for o in G.output}; g2=onnx.ModelProto(); g2.CopyFrom(g)
for n in G.node:
    for o in n.output:
        if o and o not in have: g2.graph.output.append(onnx.helper.make_empty_tensor_value_info(o))
so=ort.SessionOptions(); so.graph_optimization_level=ort.GraphOptimizationLevel.ORT_DISABLE_ALL
s=ort.InferenceSession(g2.SerializeToString(),so); N=s.get_inputs()[1].shape[0]; r=np.random.default_rng(3)
feed={'spec':r.normal(size=(1,1,481,2)).astype('f4')*.01,'state_in':r.normal(size=N).astype('f4')*.1}
V=dict(zip([o.name for o in s.get_outputs()],s.run(None,feed)))
for i in G.initializer: V[i.name]=nh.to_array(i)
V.update(feed); dyn={'spec','state_in'}
blob=[];off=0
def W(a):
    global off
    a=np.ascontiguousarray(a,'f4').ravel(); p=off; pad=-len(a)%16; blob.append(np.r_[a,np.zeros(pad,'f4')]); off+=len(a)+pad; return f'(w+{p})'
name={'spec':'in','state_in':'st'}; sizes=[]; body=[]; runs=[]
def buf(o):
    v=f't{len(sizes)}'; sizes.append((v,V[o].size)); name[o]=v; return v
def pack(M): # M[in][out] -> panels of 16 outputs
    n=M.shape[1]; q=-n%16; M=np.pad(M,((0,0),(0,q))); return W(np.concatenate([M[:,j:j+16].ravel() for j in range(0,n+q,16)]))
def ref(i): return name[i] if i in dyn else W(V[i])
def move(o,srcs): # srcs: list of (cname, index array) , one per output element: (source number, index)
    d=buf(o); which,idx=srcs[1].ravel(),srcs[2].ravel(); k=0; n=len(idx); R=[]
    brk=np.flatnonzero((np.diff(idx)!=1)|(np.diff(which)!=0))+1; st=np.r_[0,brk]; ln=np.diff(np.r_[st,n])
    if len(st)<=8:
        for a,l in zip(st,ln): body.append(f'memcpy({d}+{a},{srcs[0][which[a]]}+{idx[a]},{l}*4);')
    elif (ln==1).all() and len(set(which))==1 or ln.mean()<3:
        for q in sorted(set(which)):
            m=np.flatnonzero(which==q); same=len(m)==n; t=f'x{len(runs)}'; runs.append((t,idx[m]));
            if same: body.append(f'for(int i=0;i<{n};i++){d}[i]={srcs[0][q]}[{t}[i]];')
            else: u=f'x{len(runs)}'; runs.append((u,m)); body.append(f'for(int i=0;i<{len(m)};i++){d}[{u}[i]]={srcs[0][q]}[{t}[i]];')
    else:
        for q in sorted(set(which)):
            m=which[st]==q; t=f'x{len(runs)}'; runs.append((t,np.c_[st[m],idx[st[m]],ln[m]].ravel()))
            body.append(f'for(int i=0;i<{int(m.sum())};i++)memcpy({d}+{t}[3*i],{srcs[0][q]}+{t}[3*i+1],{t}[3*i+2]*4u);')
ident=lambda i:np.arange(V[i].size).reshape(V[i].shape)
def bc(i,o): # expression with broadcast
    a=V[i]; sh=V[o].shape
    if a.size==1 and i not in dyn: return repr(float(a.ravel()[0]))+'f'
    if i not in dyn: return W(np.broadcast_to(a,sh))+'[i]'
    if a.size==V[o].size: return name[i]+'[i]'
    x=np.broadcast_to(ident(i),sh).ravel(); t=f'x{len(runs)}'; runs.append((t,x)); return f'{name[i]}[{t}[i]]'
bin={'Add':'+','Sub':'-','Mul':'*','Div':'/'}
for n in G.node:
    if not any(i in dyn for i in n.input): continue
    A={a.name:onnx.helper.get_attribute_value(a) for a in n.attribute}; T=n.op_type; I=list(n.input); o=n.output[0]; dyn|=set(x for x in n.output if x); L=V[o].size
    if T in('Reshape','Squeeze','Unsqueeze','Flatten','Identity'): name[o]=name[I[0]]
    elif T in bin: a,b=bc(I[0],o),bc(I[1],o); body.append(f'for(int i=0;i<{L};i++){buf(o)}[i]={a}{bin[T]}{b};')
    elif T=='Pow': assert V[I[1]].ravel()[0]==2; a=name[I[0]]; body.append(f'for(int i=0;i<{L};i++){buf(o)}[i]={a}[i]*{a}[i];')
    elif T in('Sqrt','Log'): a=name[I[0]]; body.append(f'for(int i=0;i<{L};i++){buf(o)}[i]={"sqrtf" if T=="Sqrt" else "logf"}({a}[i]);')
    elif T=='Relu': a=name[I[0]]; body.append(f'for(int i=0;i<{L};i++){buf(o)}[i]={a}[i]>0?{a}[i]:0;')
    elif T in('Sigmoid','Tanh'): a=name[I[0]]; body.append(f'v{T.lower()}({buf(o)},{a},{L});')
    elif T=='ReduceSum':
        sh=V[I[0]].shape; ax=int(V[I[1]].ravel()[0])%len(sh); m=sh[ax]; q=int(np.prod(sh[ax+1:])); p=int(np.prod(sh[:ax])); a=name[I[0]]; d=buf(o)
        body.append(f'for(int i=0;i<{p};i++)for(int k=0;k<{q};k++){{float s=0;for(int j=0;j<{m};j++)s+={a}[(i*{m}+j)*{q}+k];{d}[i*{q}+k]=s;}}')
    elif T in('Transpose','Slice','Gather','Pad'):
        x=ident(I[0])
        if T=='Transpose': y=x.transpose(A['perm'])
        elif T=='Gather': y=np.take(x,V[I[1]],A.get('axis',0))
        elif T=='Slice':
            q=[V[i].ravel() for i in I[1:] if i]; ax=q[2] if len(q)>2 else range(len(q[0])); sp=q[3] if len(q)>3 else [1]*len(q[0]); sl=[slice(None)]*x.ndim
            for b,e,a,p in zip(q[0],q[1],ax,sp): sl[int(a)]=slice(int(b),int(e),int(p))
            y=x[tuple(sl)]
        else:
            p=V[I[1]].ravel(); k=x.ndim; mode=A.get('mode',b'constant').decode(); pw=[(int(p[i]),int(p[i+k])) for i in range(k)]; y=np.pad(x,pw,constant_values=-1) if mode=='constant' else np.pad(x,pw,mode=mode)
        assert y.shape==V[o].shape,(T,n.name)
        if (y<0).any(): z=W(np.zeros(1)); wh=(y<0).astype(int); move(o,([name[I[0]],z],wh,np.where(y<0,0,y)))
        else: move(o,([name[I[0]]],np.zeros_like(y),y))
    elif T=='Split':
        cut=np.cumsum([V[x].shape[A['axis']] for x in n.output])[:-1]
        for x,y in zip(n.output,np.split(ident(I[0]),cut,A['axis'])): move(x,([name[I[0]]],np.zeros_like(y),y))
    elif T=='Concat':
        move(o,([ref(i) for i in I],np.concatenate([np.full(V[i].shape,k) for k,i in enumerate(I)],A['axis']),np.concatenate([ident(i) for i in I],A['axis'])))
    elif T in('Gemm','MatMul'):
        M=V[I[1]]
        if I[1] in dyn: sys.exit('dynamic matmul '+n.name+str([V[i].shape for i in I]))
        if T=='Gemm': assert A.get('alpha',1)==1 and A.get('beta',1)==1 and not A.get('transA'); M=M.T if A.get('transB') else M
        if M.ndim==2:
            b=W(np.pad(np.broadcast_to(V[I[2]],(M.shape[1],)),(0,-M.shape[1]%16))) if len(I)>2 else 'zero'
            body.append(f'gemm({buf(o)},{name[I[0]]},{pack(M)},{b},{V[I[0]].size//M.shape[0]},{M.shape[0]},{M.shape[1]});')
        else: # one matrix per group: [..,G,rows,in] x [..,G,in,out]
            X=V[I[0]]; gi=int(np.prod(M.shape[:-2])); assert X.shape[:-2]==M.shape[:-2] or int(np.prod(X.shape[:-2]))==gi,(X.shape,M.shape); a,b_,c=X.shape[-2],M.shape[-2],M.shape[-1]; d=buf(o)
            for k,m in enumerate(M.reshape(gi,b_,c)): body.append(f'gemm({d}+{k*a*c},{name[I[0]]}+{k*a*b_},{pack(m)},zero,{a},{b_},{c});')
    elif T=='LayerNormalization': k=V[I[0]].shape[-1]; body.append(f'lnorm({buf(o)},{name[I[0]]},{W(V[I[1]])},{W(V[I[2]])},{L//k},{k},{A["epsilon"]!r}f);')
    elif T=='GRU':
        S,B,X=V[I[0]].shape; H=A['hidden_size']; assert B==1 and A['linear_before_reset']==1; D=2 if A.get('direction',b'')==b'bidirectional' else 1
        assert len(I)<6 or not I[5] or (I[5] not in dyn and not V[I[5]].any()); w_,r_,b_=V[I[1]],V[I[2]],V[I[3]]; d=buf(o)
        for k in range(D): body.append(f'gru({d},{name[I[0]]},{pack(w_[k].T)},{pack(r_[k].T)},{W(b_[k][:3*H]+np.r_[b_[k][3*H:5*H],np.zeros(H)])},{W(np.r_[np.zeros(2*H),b_[k][5*H:]])},{S},{X},{H},{D},{k});')
        assert not any(q in m.input for m in G.node for q in n.output[1:] if q)
    elif T=='Conv':
        Wt=V[I[1]]; gr=A['group']; oc,_,kh,kw=Wt.shape; _,ic,ih,iw=V[I[0]].shape; ow=V[o].shape[3]; assert V[o].shape[2]==1 and A['pads'][0]==A['pads'][2]==0 and kh==ih
        b=W(np.pad(V[I[2]],(0,-oc%16))) if len(I)>2 else None; p,sw=A['pads'][1],A['strides'][1]
        if gr==1: body.append(f'conv({buf(o)},{name[I[0]]},{pack(Wt.reshape(oc,-1).T)},{b or "zero"},{ic},{ih},{iw},{oc},{ow},{kw},{sw},{p});')
        else: assert gr==ic==oc and kh==1; body.append(f'dconv({buf(o)},{name[I[0]]},{W(Wt)},{b or "0"},{oc},{iw},{ow},{kw},{sw},{p});')
    else: sys.exit('no rule for '+T)
arr=lambda t,a:f'static const int {t}[{len(a)}]={{{",".join(map(str,np.asarray(a).tolist()))}}};'
with open(out+'/net8.c','w') as f:
    f.write('// SPDX-License-Identifier: Apache-2.0\n// Made by tools/voice-model/gen.py from DPDFNet by Ceva (dpdfnet8_48khz_hr.onnx). Do not edit.\n#include "kernels.h"\n'+''.join(arr(*x)+'\n' for x in runs))
    f.write(f'enum {{ NET_STATE={N}, NET_WEIGHTS={off} }};\n'+'// Taken when the network is opened: nobody pays for it who never uses it.\nstatic struct {\n'+''.join(f'float {a}[{(b+15)//16*16}];\n' for a,b in sizes)+'} *M;\n'+''.join(f'#define {a} M->{a}\n' for a,_ in sizes))
    f.write('static void net_run(const float*restrict w,const float*in,const float*st,float*out,float*st_out){\n'+'\n'.join(body)+f'\nmemcpy(out,{name["spec_e"]},{V["spec_e"].size}*4);memcpy(st_out,{name["state_out"]},{N}*4);\n}}\n')
np.concatenate(blob).tofile(out+'/weights.d8.bin')
# the state a call starts with: the usual loudness of each band, then zeros
meta={p.key:p.value for p in g.metadata_props}; init=np.r_[tuple(np.array(meta[k].split(','),'f4') for k in('erb_norm_init','spec_norm_init'))]
np.r_[init,np.zeros(N-len(init),'f4')].astype('f4').tofile(out+'/init.d8.bin')
print('ops',len(body),'weights',off*4//1024,'KB','work memory',sum(b for _,b in sizes)*4//1024,'KB')
