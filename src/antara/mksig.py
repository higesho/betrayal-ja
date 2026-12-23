# 命令列から検索用の型（sigs.h）を作る。番地になりうる 32 ビット値と call/jmp の飛び先は ?? にし、一意になるまで伸ばす
import pickle,bisect,pefile,struct,sys
W={'setfont':0x4bad52,'width':0x4baeb3,'drawch':0x4bb2b2,'wrap':0x4bb3c2}
b,L,imp=pickle.load(open('work/dis.pkl','rb')); A=[l[0] for l in L]
p=pefile.PE('../../Betrayal in Antara/ANTARAR.EXE',fast_load=True); s=p.sections[0]; T=s.get_data(); B=b+s.VirtualAddress
import capstone
cs=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32); cs.detail=True
def pat(a,n):
    o=[]
    for i in cs.disasm(T[a-B:a-B+n+16],a):
        by=[x for x in i.bytes]
        for off,sz in ((i.disp_offset,i.disp_size),(i.imm_offset,i.imm_size)):
            if sz==4 and off:
                v=struct.unpack_from('<I',bytes(i.bytes),off)[0]
                if 0x400000<=v<0x710000 or i.mnemonic in('call','jmp') or i.mnemonic[0]=='j':
                    for k in range(4): by[off+k]=None
        o+=by
        if len(o)>=n: break
    return o
def find(pt):
    # 最長の固定部分で絞ってから照合
    best=(0,0);i=0
    while i<len(pt):
        j=i
        while j<len(pt) and pt[j] is not None: j+=1
        if j-i>best[1]: best=(i,j-i)
        i=j+1
    k=bytes(pt[best[0]:best[0]+best[1]]); r=[]; q=-1
    while 1:
        q=T.find(k,q+1)
        if q<0: return r
        z=q-best[0]
        if z>=0 and all(x is None or T[z+i]==x for i,x in enumerate(pt)): r.append(B+z)
o=['/* 生成: tools/mksig.py */']
for n,a in W.items():
    pt=pat(a,56); r=find(pt); print(n,hex(a),len(pt),[hex(x) for x in r]); assert r==[a]
    o.append('#define SIG_%s "%s"'%(n.upper(),' '.join('??' if x is None else '%02X'%x for x in pt)))
open('src/sigs.h','w').write('\n'.join(o)+'\n')
