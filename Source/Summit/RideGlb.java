package com.epicgames.unreal;

import android.opengl.Matrix;
import org.json.*;
import java.nio.*;
import java.util.*;

// Self-contained GLB 2.0: uncompressed triangles, static scene, one BIN buffer.
final class RideGlb {
    private JSONObject doc;
    private ByteBuffer bin;
    private final float[] vertices=new float[900000];
    private int count, visits, primitives;
    private static void check(boolean ok) throws Exception {
        if(!ok) throw new Exception("Use an uncompressed GLB under 100k triangles");
    }
    private static float[] identity(){
        float[] m=new float[16]; Matrix.setIdentityM(m,0);return m;
    }
    float[] parse(byte[] file) throws Exception {
        ByteBuffer b=ByteBuffer.wrap(file).order(ByteOrder.LITTLE_ENDIAN);
        check(b.getInt()==0x46546c67 && b.getInt()==2 && b.getInt()==file.length);
        int n=b.getInt();
        check(n>0 && n<=2097152 && b.getInt()==0x4e4f534a && n<=b.remaining()-8);
        String json=new String(file,20,n,"UTF-8");
        int depth=0; boolean quote=false;
        for(int i=0;i<json.length();i++){
            char c=json.charAt(i);
            if(quote && c=='\\'){i++;continue;}
            if(c=='"')quote=!quote;
            if(!quote && (c=='{' || c=='['))check(++depth<48);
            if(!quote && (c=='}'||c==']'))check(--depth>=0);
        }
        doc=new JSONObject(json);
        b.position(20+n);
        int length=b.getInt();
        check(length>0 && b.getInt()==0x004e4942 && length<=b.remaining());
        bin=b.slice().order(ByteOrder.LITTLE_ENDIAN); bin.limit(length);
        check(!doc.getJSONArray("buffers").getJSONObject(0).has("uri"));
        JSONArray roots=doc.getJSONArray("scenes").getJSONObject(doc.optInt("scene",0)).getJSONArray("nodes");
        for(int i=0;i<roots.length();i++) node(roots.getInt(i),identity(),0);
        check(count>0);
        return Arrays.copyOf(vertices,count);
    }
    private void node(int id,float[] parent,int depth)throws Exception {
        check(depth<48 && ++visits<=4096);
        JSONObject o=doc.getJSONArray("nodes").getJSONObject(id);
        float[] m=identity(),world=new float[16];
        if(o.has("matrix")){
            for(int i=0;i<16;i++) m[i]=(float)o.getJSONArray("matrix").getDouble(i);
        } else {
            JSONArray t=o.optJSONArray("translation"),r=o.optJSONArray("rotation"),s=o.optJSONArray("scale");
            if(t!=null) Matrix.translateM(m,0,(float)t.getDouble(0),(float)t.getDouble(1),(float)t.getDouble(2));
            if(r!=null){
                double w=Math.max(-1,Math.min(1,r.getDouble(3)));
                if(Math.abs(w)<.999999)Matrix.rotateM(m,0,(float)Math.toDegrees(2*Math.acos(w)),
                    (float)r.getDouble(0),(float)r.getDouble(1),(float)r.getDouble(2));
            }
            if(s!=null) Matrix.scaleM(m,0,(float)s.getDouble(0),(float)s.getDouble(1),(float)s.getDouble(2));
        }
        Matrix.multiplyMM(world,0,parent,0,m,0);
        if(o.has("mesh")){
            JSONArray parts=doc.getJSONArray("meshes").getJSONObject(o.getInt("mesh")).getJSONArray("primitives");
            for(int i=0;i<parts.length();i++){
                check(++primitives<=4096);
                JSONObject part=parts.getJSONObject(i);
                if(part.optInt("mode",4)!=4)continue;
                Access p=new Access(part.getJSONObject("attributes").getInt("POSITION"),true);
                Access ix=part.has("indices")?new Access(part.getInt("indices"),false):null;
                int len=ix==null?p.size:ix.size;
                check(len%3==0 && len<=(vertices.length-count)/3);
                float[] v={0,0,0,1},out=new float[4];
                for(int j=0;j<len;j++){
                    int k=ix==null?j:ix.index(j);
                    check(k>=0 && k<p.size);
                    for(int a=0;a<3;a++)v[a]=bin.getFloat(p.start+k*p.stride+4*a);
                    Matrix.multiplyMV(out,0,world,0,v,0);
                    for(float x:out)check(Float.isFinite(x)&&Math.abs(x)<1e7);
                    vertices[count++]=-out[2];vertices[count++]=out[0];vertices[count++]=out[1];
                }
            }
        }
        JSONArray children=o.optJSONArray("children");
        if(children!=null)for(int i=0;i<children.length();i++)node(children.getInt(i),world,depth+1);
    }
    private class Access {
        int size,stride,start,width;
        Access(int i,boolean pos)throws Exception{
            JSONObject a=doc.getJSONArray("accessors").getJSONObject(i);
            JSONObject v=doc.getJSONArray("bufferViews").getJSONObject(a.getInt("bufferView"));
            check(v.optInt("buffer",0)==0 && !a.has("sparse"));
            int type=a.getInt("componentType");
            check(pos?type==5126 && "VEC3".equals(a.getString("type")):
                (type==5121||type==5123||type==5125)&&"SCALAR".equals(a.getString("type")));
            width=pos?12:type==5121?1:type==5123?2:4;
            int base=v.optInt("byteOffset",0),skip=a.optInt("byteOffset",0),bytes=v.getInt("byteLength");
            size=a.getInt("count"); stride=v.optInt("byteStride",width);
            check(size>0 && size<=300000 && stride>=width && stride<=252 && base>=0 && skip>=0 &&
                (long)skip+(size-1L)*stride+width<=bytes && (long)base+bytes<=bin.limit());
            start=base+skip;
        }
        int index(int i){
            int at=start+i*stride;
            return width==1?bin.get(at)&255:width==2?bin.getShort(at)&65535:bin.getInt(at);
        }
    }
}
