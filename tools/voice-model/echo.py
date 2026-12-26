#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""echo.py GGUF OUT: the numbers of the echo removal network, LocalVQE (Apache-2.0), as one flat file.

Input: localvqe-v1.4-aec-200K-f32.gguf of https://huggingface.co/LocalAI-io/LocalVQE,
SHA-256 b6e43138588a83bfe903ab5e143b4020b91c1e1629f5a575ac5855ff0003c731.
OUT: 'LVQ1', six settings and the channels, then name, length and data of each tensor.
"""
import struct,sys
b=open(sys.argv[1],'rb').read();p=0
def rd(f):
    global p;v=struct.unpack_from('<'+f,b,p);p+=struct.calcsize('<'+f);return v[0]
def st():
    global p;n=rd('Q');s=b[p:p+n];p+=n;return s.decode()
T={0:'B',1:'b',2:'H',3:'h',4:'I',5:'i',6:'f',7:'?',10:'Q',11:'q',12:'d'}
def val(t):
    if t==8:return st()
    if t==9:
        e=rd('I');return [val(e) for _ in range(rd('Q'))]
    return rd(T[t])
assert b[:4]==b'GGUF';p=4;assert rd('I')==3;nt,nk=rd('Q'),rd('Q');kv={}
for _ in range(nk):k=st();kv[k]=val(rd('I'))
ts=[]
for _ in range(nt):
    n=st();d=[rd('Q') for _ in range(rd('I'))];t=rd('I');o=rd('Q');c=1
    for x in d:c*=x
    assert t==0,(n,t);ts.append((n,c,o))
al=kv.get('general.alignment',32);p=(p+al-1)//al*al;g=lambda k:kv['localvqe.'+k]
ch=lambda s:[g(f'{s}_channels.{i}') for i in range(g(s+'_channels.count'))]
m,f=ch('mic'),ch('far')
with open(sys.argv[2],'wb') as o:
    o.write(b'LVQ1'+struct.pack('<5if',g('n_freq_bins'),g('dmax'),g('align_hidden'),g('kernel_size_h'),g('kernel_size_w'),g('power_law_c')))
    for c in m,f:o.write(struct.pack(f'<i{len(c)}i',len(c),*c))
    o.write(struct.pack('<i',len(ts)))
    for n,c,q in ts:o.write(struct.pack('<ii',len(n),c)+n.encode()+b[p+q:p+q+4*c])
print(len(ts),'tensors',sum(c for _,c,_ in ts),'numbers',m,f,{k:v for k,v in kv.items() if 'sha' in k or 'version' in k or 'arch' in k})
