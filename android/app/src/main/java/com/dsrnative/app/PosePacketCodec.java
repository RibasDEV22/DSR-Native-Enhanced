package com.dsrnative.app;

import android.util.Base64;
import org.json.JSONArray;
import org.json.JSONObject;
import java.nio.ByteBuffer;
import java.util.UUID;

/** Compact, lossless representation of psv=3 snapshots. No quantization,
 * cross-packet delta dependencies or changes to the gameplay decoder. */
final class PosePacketCodec {
    private static final int STATE=492, ATTACK=256, MAX=8192;
    private static void uuid(ByteBuffer b,String id){UUID u=UUID.fromString(id);b.putLong(u.getMostSignificantBits()).putLong(u.getLeastSignificantBits());}
    private static String uuid(ByteBuffer b){return new UUID(b.getLong(),b.getLong()).toString();}
    static byte[] pack(byte[] json){
        try{
            JSONObject root=new JSONObject(new String(json,java.nio.charset.StandardCharsets.UTF_8));
            if(root.optInt("psv")!=3)return null;
            JSONArray rows=root.optJSONArray("states");
            int n=rows==null?1:rows.length();
            if(n<1||n>6)return null;
            ByteBuffer b=ByteBuffer.allocate(MAX);
            b.put((byte)(rows==null?0:n));uuid(b,root.getString("room"));
            for(int i=0;i<n;i++){
                JSONObject row=rows==null?root:rows.getJSONObject(i);
                if(rows!=null){uuid(b,row.getString("id"));b.putLong(row.getLong("age"));}
                b.putInt(row.getInt("seq"));
                byte[] state=Base64.decode(row.getString("s"),Base64.NO_WRAP);
                if(state.length!=STATE)return null;
                byte[] attack=row.has("attack")?Base64.decode(row.getString("attack"),Base64.NO_WRAP):null;
                if(attack!=null&&attack.length!=ATTACK)return null;
                JSONArray landing=row.optJSONArray("landing");
                if(landing!=null&&landing.length()!=3)return null;
                int flags=(row.has("loopMask")?1:0)|(landing!=null?2:0)|(attack!=null?4:0);
                b.put((byte)flags).put(state);
                if((flags&1)!=0)b.putInt(row.getInt("loopMask"));
                if(landing!=null)for(int j=0;j<3;j++)b.putInt(landing.getInt(j));
                if(attack!=null)b.put(attack);
            }
            return java.util.Arrays.copyOf(b.array(),b.position());
        }catch(Exception ex){return null;}
    }
    static String unpack(byte[] data){
        try{
            ByteBuffer b=ByteBuffer.wrap(data);
            int n=b.get()&255;if(n>6)return null;
            JSONObject root=MultiplayerClient.json("psv",3,"room",uuid(b));
            JSONArray rows=n==0?null:new JSONArray();
            for(int i=0;i<Math.max(n,1);i++){
                JSONObject row=n==0?root:new JSONObject();
                if(n!=0){row.put("id",uuid(b));row.put("age",b.getLong());}
                row.put("seq",b.getInt());int flags=b.get()&255;if(flags>7)return null;
                byte[] state=new byte[STATE];b.get(state);row.put("s",Base64.encodeToString(state,Base64.NO_WRAP));
                if((flags&1)!=0)row.put("loopMask",b.getInt());
                if((flags&2)!=0){JSONArray landing=new JSONArray();for(int j=0;j<3;j++)landing.put(b.getInt());row.put("landing",landing);}
                if((flags&4)!=0){byte[] attack=new byte[ATTACK];b.get(attack);row.put("attack",Base64.encodeToString(attack,Base64.NO_WRAP));}
                if(rows!=null)rows.put(row);
            }
            if(b.hasRemaining())return null;
            if(rows!=null)root.put("states",rows);
            String result=root.toString();return result.length()<=MAX?result:null;
        }catch(Exception ex){return null;}
    }
}
