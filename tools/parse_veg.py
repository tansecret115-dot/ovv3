import struct, sys

def guid(b):
    a,b2,c=struct.unpack("<IHH",b[:8])
    return f"{a:08x}-{b2:04x}-{c:04x}-{b[8:10].hex()}-{b[10:].hex()}"

data=open(sys.argv[1],"rb").read()

def parse_chunk(buf, base, depth=0):
    # returns list of (offset, id, size, children_or_None)
    pos=0; n=len(buf); out=[]
    while pos < n:
        if pos+24>n:
            print("  "*depth, f"leftover {n-pos} @ {base+pos}")
            break
        if buf[pos:pos+8]==b'\x00'*8:
            k=pos
            while k<n and buf[k]==0: k+=1
            if k>pos:
                print("  "*depth, f"padding {k-pos} @ {base+pos}")
                pos=k; continue
        cid=buf[pos:pos+16]
        size=struct.unpack("<Q",buf[pos+16:pos+24])[0]
        if size<24 or pos+size>n:
            print("  "*depth, f"INVALID size={size} @ {base+pos}")
            break
        indent="  "*depth
        is_riff = cid[:4]==b'riff'
        is_list = cid[:4]==b'list'
        print(f"{indent}@{base+pos:04x} id={guid(cid)} size={size} riff={is_riff} list={is_list}")
        content_start = pos+24
        content_size = size-24
        content = buf[content_start:content_start+content_size]
        if is_riff:
            formtype = content[:16]
            print(f"{indent}  formtype={guid(formtype)}")
            parse_chunk(content[16:], base+content_start+16, depth+1)
        elif is_list:
            listtype = content[:16]
            print(f"{indent}  listtype={guid(listtype)}")
            parse_chunk(content[16:], base+content_start+16, depth+1)
        else:
            # leaf: show first 32 bytes
            asc=''.join(chr(x) if 32<=x<127 else '.' for x in content[:32])
            print(f"{indent}  leaf preview: {content[:32].hex()}  {asc}")
        pos += size
        if pos % 8:
            pos += 8-(pos%8)
    return

parse_chunk(data, 0, 0)
