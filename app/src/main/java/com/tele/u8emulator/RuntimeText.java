package com.tele.u8emulator;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.LocaleList;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.List;

// Startup failures and launcher callbacks can occur without a live WebView.
final class RuntimeText {
    private static SharedPreferences preferences(Context context) {
        return context.getSharedPreferences("frontend",Context.MODE_PRIVATE);
    }

    static void setLocale(Context context,String id) {
        if(id.isEmpty() || id.matches("[a-zA-Z0-9_-]{1,32}"))
            preferences(context).edit().putString("locale",id).apply();
    }

    private static String select(Context context,List<String> files) {
        String selected=preferences(context).getString("locale","")+".lc";
        if(files.contains(selected))return selected;
        LocaleList locales=context.getResources().getConfiguration().getLocales();
        for(int i=0;i<locales.size();i++) {
            String exact=locales.get(i).toString()+".lc";
            if(files.contains(exact))return exact;
            String prefix=locales.get(i).getLanguage()+"_";
            for(String file:files)if(file.startsWith(prefix)&&file.endsWith(".lc"))return file;
        }
        return "en_US.lc";
    }

    static String get(Context context,String key) {
        try {
            String file=select(context,Arrays.asList(context.getAssets().list("locales")));
            String value=lookup(context,file,key);
            if(value==null && !file.equals("en_US.lc"))value=lookup(context,"en_US.lc",key);
            if(value!=null)return value;
        } catch(IOException ignored) {}
        return key;
    }

    private static String lookup(Context context,String file,String key) throws IOException {
        try(BufferedReader reader=new BufferedReader(new InputStreamReader(
                context.getAssets().open("locales/"+file),StandardCharsets.UTF_8))) {
            for(String line;(line=reader.readLine())!=null;) {
                int split=line.indexOf('=');
                if(split<1 || !line.substring(0,split).trim().equals(key))continue;
                return line.substring(split+1).trim().replace("\\n","\n").replace("\\t","\t")
                    .replace("\\r","\r").replace("\\\\","\\");
            }
        }
        return null;
    }
}
