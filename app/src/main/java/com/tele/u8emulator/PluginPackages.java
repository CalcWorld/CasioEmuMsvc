package com.tele.u8emulator;

import android.content.Context;
import android.content.Intent;
import android.content.pm.*;
import android.content.res.AssetManager;
import android.os.Bundle;
import android.util.Log;
import org.json.JSONArray;
import org.json.JSONObject;
import java.io.*;
import java.util.*;
import java.util.zip.*;

/** Installed Android packages are the distribution container for the same
 * native server-plugin ABI. Never load legacy ImGui APKs or their Java code. */
final class PluginPackages {
    static final String ACTION="com.tele.u8emulator.SERVER_PLUGIN"+(BuildConfig.DEBUG?".debug":"");
    private static final String TAG="CasioEmu";
    static File discover(Context app) throws IOException {
        File base=new File(app.getCacheDir(),"server-plugins-v1");
        if(!base.isDirectory()&&!base.mkdirs())throw new IOException("Plugin cache unavailable");
        // Discovery runs on HOST before nativeCreate, never during a live session.
        if(WorkerConnection.idle()) {
            File[] stale=base.listFiles((dir,name)->name.matches("installed-[0-9a-f-]{36}"));
            if(stale!=null)for(File dir:stale)deleteGenerated(dir);
        }
        File root=new File(base,"installed-"+UUID.randomUUID());
        if(!root.mkdir())throw new IOException("Plugin cache unavailable");
        PackageManager pm=app.getPackageManager();
        HashSet<String> packages=new HashSet<>(),ids=new HashSet<>();
        for(ResolveInfo candidate:pm.queryIntentActivities(new Intent(ACTION),0)) {
            if(candidate.activityInfo==null || !packages.add(candidate.activityInfo.packageName))continue;
            File staged=null;
            try {
                ApplicationInfo info=pm.getApplicationInfo(candidate.activityInfo.packageName,PackageManager.GET_META_DATA);
                Bundle metadata=info.metaData;
                if(metadata==null||metadata.getInt("casioemu.plugin.abi",0)!=1)continue;
                String id=metadata.getString("casioemu.plugin.id","");
                if(!id.matches("[A-Za-z][A-Za-z0-9_-]{0,39}"))continue;
                if(!ids.add(id)) {
                    deleteGenerated(new File(root,id));
                    Log.w(TAG,"Duplicate plugin ID: "+id);
                    continue;
                }
                AssetManager assets=pm.getResourcesForApplication(info).getAssets();
                byte[] manifest;
                try(InputStream stream=assets.open("plugin.json")){manifest=read(stream);}
                JSONObject plugin=new JSONObject(Game.text(manifest));
                if(!id.equals(plugin.optString("id")) || plugin.optInt("abi")!=1 || !supportsAndroid(plugin))continue;
                staged=new File(root,".plugin-"+UUID.randomUUID());
                if(!staged.mkdir())throw new IOException("Plugin staging unavailable");
                try(OutputStream output=new FileOutputStream(new File(staged,"plugin.json"))){output.write(manifest);}
                if(Arrays.asList(assets.list("")).contains("card.json"))
                    try(InputStream card=assets.open("card.json")){copy(card,new File(staged,"card.json"));}
                String[] abis={Game.nativeAbi()};
                ArrayList<String> paths=new ArrayList<>();paths.add(info.sourceDir);
                if(info.splitSourceDirs!=null)Collections.addAll(paths,info.splitSourceDirs);
                if(!library(paths,abis,id,new File(staged,id+".so")))throw new IOException("Missing compatible native library");
                if(!staged.renameTo(new File(root,id)))throw new IOException("Cannot publish plugin");
                staged=null;
            }catch(Exception failure){Log.w(TAG,"Installed server plugin cannot be loaded");}
            finally{if(staged!=null)deleteGenerated(staged);}
        }
        return root;
    }
    static boolean supportsAndroid(JSONObject plugin) {
        // Compatibility for installed ABI-v1 APKs built before platforms.
        if(!plugin.has("platforms"))return plugin.optBoolean("android");
        JSONArray platforms=plugin.optJSONArray("platforms");
        if(platforms==null)return false;
        boolean supported=false;
        for(int i=0;i<platforms.length();i++) {
            Object platform=platforms.opt(i);
            if(!(platform instanceof String))return false;
            if("android".equals(platform))supported=true;
        }
        return supported;
    }
    private static byte[] read(InputStream stream) throws IOException {
        ByteArrayOutputStream result=new ByteArrayOutputStream();
        byte[] buffer=new byte[8192];int count;
        while((count=stream.read(buffer))!=-1)result.write(buffer,0,count);
        return result.toByteArray();
    }
    private static boolean library(List<String> paths,String[] abis,String id,File output) throws IOException {
        for(String abi:abis)for(String apk:paths){
            try(ZipFile zip=new ZipFile(apk)){
                ZipEntry library=zip.getEntry("lib/"+abi+"/lib"+id+".so");
                if(library==null||library.isDirectory())continue;
                try(InputStream stream=zip.getInputStream(library)){
                    copy(stream,output);
                }
                if(!output.setReadOnly())throw new IOException("Unable to make plugin library read-only");
                return true;
            }
        }
        return false;
    }
    private static void copy(InputStream input,File file)throws IOException{
        try(OutputStream output=new FileOutputStream(file)){
            byte[] buffer=new byte[8192];int count;
            while((count=input.read(buffer))!=-1)output.write(buffer,0,count);
        }
    }
    // Only generated private cache directories are passed here, never user files.
    static void deleteGenerated(File path) {
        if(path==null)return;
        // Do not follow links, even if a previously loaded plugin changed
        // its optional cache contents.
        try{
            if(!android.system.OsConstants.S_ISDIR(android.system.Os.lstat(path.getAbsolutePath()).st_mode)){
                path.delete();return;
            }
        }catch(android.system.ErrnoException missing){return;}
        File[] children=path.listFiles();
        if(children!=null)for(File child:children)deleteGenerated(child);
        path.delete();
    }
}
