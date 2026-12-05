#!/usr/bin/env python3
"""Stage 5 VEGAS 3.0 .veg recursive RIFF64 parser (read-only)."""
import struct, sys, json, os

def guid(b):
    a,b2,c=struct.unpack("<IHH",b[:8])
    return f"{a:08x}-{b2:04x}-{c:04x}-{b[8:10].hex()}-{b[10:].hex()}"

def parse_chunks(buf, base, depth=0, path=""):
    pos=0; n=len(buf); out=[]
    while pos < n:
        if pos+24>n:
            # trailing unknown bytes preserved
            if n-pos>0:
                out.append({"offset":base+pos,"type":"trailing","size":n-pos,"path":path,"hex":buf[pos:].hex()})
            break
        if buf[pos:pos+8]==b'\x00'*8:
            k=pos
            while k<n and buf[k]==0: k+=1
            if k>pos:
                out.append({"offset":base+pos,"type":"padding","size":k-pos,"path":path})
                pos=k; continue
        cid=buf[pos:pos+16]
        size=struct.unpack("<Q",buf[pos+16:pos+24])[0]
        if size<24 or pos+size>n:
            out.append({"offset":base+pos,"type":"invalid","id":cid.hex(),"size":size,"remaining":n-pos,"path":path})
            break
        content=buf[pos+24:pos+size]
        is_riff = cid[:4]==b'riff'
        is_list = cid[:4]==b'list'
        entry={"offset":base+pos,"id":guid(cid),"id_raw":cid.hex(),"size":size,"content_size":size-24,"depth":depth,"path":path,"is_list":is_list,"is_riff":is_riff}
        if is_riff:
            entry["formtype"]=guid(content[:16])
            entry["children"]=parse_chunks(content[16:], base+pos+40, depth+1, path+"/riff")
        elif is_list:
            entry["listtype"]=guid(content[:16])
            entry["children"]=parse_chunks(content[16:], base+pos+40, depth+1, path+"/list")
        else:
            entry["type"]="leaf"
            entry["content_hex"]=content.hex()
            entry["preview"]=content[:64].hex()
        out.append(entry)
        pos += size
        if pos % 8:
            pos += 8-(pos%8)
    return out

def extract_effects(tree):
    effects=[]
    def walk(node):
        if isinstance(node, dict):
            if node.get("is_list") and node.get("listtype")=="1af0e4e4-6e7f-11d2-8705-00c04f8edb8a":
                for c in node.get("children",[]):
                    if c.get("id")=="1af0e4e6-6e7f-11d2-8705-00c04f8edb8a":
                        content=bytes.fromhex(c["content_hex"])
                        length=struct.unpack("<I",content[:4])[0]
                        clsi=content[4:20]
                        params=content[20:]
                        effects.append({"list_offset":node["offset"],"subchunk_offset":c["offset"],"declared_length":length,"clsid_raw":clsi.hex(),"params_len":len(params),"params_hex":params.hex()})
            for c in node.get("children",[]) or []:
                walk(c)
        elif isinstance(node, list):
            for x in node: walk(x)
    walk({"children":tree})
    return effects

def main():
    if len(sys.argv)<2:
        print("usage: parse_veg_stage5.py <file.veg> [--json out.json]"); sys.exit(1)
    inp=sys.argv[1]
    data=open(inp,"rb").read()
    tree=parse_chunks(data,0,0,"root")
    effects=extract_effects(tree)
    # print tree summary
    def show(node, depth=0):
        if isinstance(node, dict):
            off=node.get("offset")
            if "id" in node:
                print("  "*depth, f"@{off:04x} {node['id']} size={node['size']}")
                if node.get("is_riff"): print("  "*depth, "  formtype=",node.get("formtype"))
                if node.get("is_list"): print("  "*depth, "  listtype=",node.get("listtype"))
            for c in node.get("children",[]) or []:
                show(c, depth+1)
        elif isinstance(node, list):
            for x in node: show(x, depth)
    show({"children":tree})
    print("\nEffects found:", len(effects))
    for e in effects:
        print("  list@%s sub@%s declared_length=%d clsid=%s params_len=%d" % (hex(e["list_offset"]),hex(e["subchunk_offset"]),e["declared_length"],e["clsid_raw"],e["params_len"]))
    # json
    if "--json" in sys.argv:
        idx=sys.argv.index("--json")
        outp=sys.argv[idx+1]
        # include effects in tree root
        obj={"file":inp,"size":len(data),"tree":tree,"effects":effects}
        with open(outp,"w") as f:
            json.dump(obj,f,indent=2)
        print("JSON written to", outp)

if __name__=="__main__":
    main()
