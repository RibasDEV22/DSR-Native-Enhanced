package com.dsrnative.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/** Remember the server-signed grant, never the developer password. */
final class DeveloperGrantStore {
    private static final String ALIAS="dsrne.developer.grant.v1";
    private final SharedPreferences prefs;
    DeveloperGrantStore(Context context){prefs=context.getSharedPreferences("developer_grant",Context.MODE_PRIVATE);}
    private SecretKey key(boolean create) throws Exception {
        KeyStore ks=KeyStore.getInstance("AndroidKeyStore");ks.load(null);
        if(ks.containsAlias(ALIAS))return (SecretKey)ks.getKey(ALIAS,null);
        if(!create)return null;
        KeyGenerator generator=KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES,"AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(ALIAS,KeyProperties.PURPOSE_ENCRYPT|KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256).build());
        return generator.generateKey();
    }
    static boolean valid(String value){return value!=null&&value.length()<=160&&value.matches("v1\\.\\d{13}\\.[A-Za-z0-9_-]{32}\\.[A-Za-z0-9_-]{43}");}
    String read(){
        String encrypted=prefs.getString("grant",null),iv=prefs.getString("iv",null);
        if(encrypted==null||iv==null)return null;
        try{
            SecretKey secret=key(false);if(secret==null)throw new IllegalStateException();
            byte[] nonce=Base64.decode(iv,Base64.NO_WRAP);
            if(nonce.length!=12||encrypted.length()>512)throw new IllegalArgumentException();
            Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.DECRYPT_MODE,secret,new GCMParameterSpec(128,nonce));
            String value=new String(cipher.doFinal(Base64.decode(encrypted,Base64.NO_WRAP)),StandardCharsets.UTF_8);
            if(valid(value))return value;
        }catch(Exception ignored){}
        clear();return null;
    }
    void write(String value){
        if(!valid(value))return;
        try{
            Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.ENCRYPT_MODE,key(true));
            byte[] encrypted=cipher.doFinal(value.getBytes(StandardCharsets.UTF_8));
            prefs.edit().putString("grant",Base64.encodeToString(encrypted,Base64.NO_WRAP))
                .putString("iv",Base64.encodeToString(cipher.getIV(),Base64.NO_WRAP)).apply();
        }catch(Exception ignored){clear();}
    }
    void clear(){prefs.edit().remove("grant").remove("iv").apply();}
}
