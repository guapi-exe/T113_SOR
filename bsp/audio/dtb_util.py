import struct

def properties(b):
    h=struct.unpack_from('>10I',b)
    assert h[0]==0xd00dfeed and h[1]==len(b)
    strings=b[h[3]:h[3]+h[8]];p=h[2];stack=[];result={}
    while True:
        token=struct.unpack_from('>I',b,p)[0];p+=4
        if token==1:
            end=b.index(0,p);stack.append(b[p:end].decode());p=(end+4)&~3
        elif token==2:stack.pop()
        elif token==3:
            size,nameoff=struct.unpack_from('>II',b,p);p+=8
            name=strings[nameoff:strings.index(0,nameoff)].decode()
            result[('/'.join(stack),name)]={'value':bytes(b[p:p+size]),'offset':p,'lengthOffset':p-8,'size':size}
            p=(p+size+3)&~3
        elif token==4:pass
        elif token==9:break
        else:raise ValueError(token)
    return result

if __name__=='__main__':
    from pathlib import Path
    p=properties((Path(__file__).resolve().parents[2]/'output/t113-audio-20261204/native-before.dtb').read_bytes())
    for (node,name),v in p.items():
        if any(x in node for x in ['codec@203','sound@203034','dummy_cpudai','pinctrl@2000000']):
            if 'pinctrl' in node and name not in ('phandle','#gpio-cells'):continue
            raw=v['value']
            print(node,name,repr(raw) if any(32<=c<=126 for c in raw) and raw.endswith(b'\0') else raw.hex())
