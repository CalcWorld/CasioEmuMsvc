package com.tele.u8emulator;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.ClipboardManager;
import android.content.ClipData;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.content.res.Configuration;
import android.content.res.AssetFileDescriptor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.os.Handler;
import android.os.Looper;
import android.os.Vibrator;
import android.provider.OpenableColumns;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.*;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;
import androidx.webkit.JavaScriptReplyProxy;
import androidx.webkit.WebMessageCompat;
import androidx.webkit.WebViewAssetLoader;
import androidx.webkit.WebViewCompat;
import androidx.webkit.WebViewFeature;

import org.json.JSONObject;
import java.io.*;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.lang.ref.WeakReference;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicInteger;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/** Existing Activity component and application/storage identity, with a
 * native-backed WebView instead of SDLActivity. */
public class Game extends Activity {
    private static final String TAG = "CasioEmu";
    static final String ORIGIN = "https://appassets.androidplatform.net";
    private static final int MAX_ONLINE_RESPONSE_SIZE = 40 * 1024 * 1024;
    private static final String ONLINE_KEY_ALIAS = "CasioEmuMsvcOnlineDeviceKey";
    private static final String ONLINE_PREFS = "casioemu_online_device";
    static { System.loadLibrary("main"); }
    static volatile Context appContext;
    static volatile File dataDirectory, internalDirectory, pluginDirectory;
    private static final ExecutorService HOST=Executors.newSingleThreadExecutor();
    private static final ExecutorService FILES=Executors.newSingleThreadExecutor();
    private static final Handler MAIN=new Handler(Looper.getMainLooper());
    private static final AtomicLong DOCUMENTS=new AtomicLong();
    private static volatile WeakReference<Game> current=new WeakReference<>(null);
    // Access only on HOST. Keep the app runtime during configuration changes.
    private static boolean nativeRunning=false;

    static native String nativeAbi();
    static native boolean nativeCreate(byte[] data,byte[] internal,byte[] plugins);
    static native void nativeDestroy();
    static native void nativeDocument(long id);
    static native void nativeMessage(long id,byte[] message);
    static native void nativePacket(long id,int channel,int nonce);
    static native void nativeFileChosen(long document,long request,long token,byte[] name,int status);
    static native void nativeForeground(boolean active);
    static native void nativeApproval(byte[] grant);
    static native byte[] nativeShortcut(byte[] folder);
    static native NativeResource nativePanel(byte[] path,byte[] revision);
    static native int nativeRunWorker(int input,int output,byte[] data,byte[] internal,
        byte[] plugins,byte[] id,byte[] logDirectory);
    static native void nativeWorkerExited(long token,int pid,int result);
    static native void nativeWebError(boolean mainFrame,int code);
    static native void nativeRendererExited(boolean crashed,boolean closing,boolean repeated);

    static byte[] utf8(String text){ return text.getBytes(StandardCharsets.UTF_8); }
    static String text(byte[] value){ return value==null?"":new String(value,StandardCharsets.UTF_8); }
    static final class NativeResource {
        final int status; final String mime; final byte[] body;
        NativeResource(int status,String mime,byte[] body){this.status=status;this.mime=mime;this.body=body;}
    }
    private FrameLayout container;
    private WebView web;
    private long document;
    private String lastUrl=ORIGIN+"/";
    private JavaScriptReplyProxy proxy;
    private final Set<JavaScriptReplyProxy> retired=Collections.newSetFromMap(new WeakHashMap<>());
    private boolean foreground, destroyed, binaryMessages;
    private long lastRendererLoss=-1;
    private String pendingGrant;
    private String pendingModel;
    private ValueCallback<Uri[]> chooser;
    private boolean choosingDirectory;
    private CompletableFuture<String> iconChoice;
    private Download download;
    private static final AtomicInteger REQUESTS=new AtomicInteger(100);
    private int chooserRequest=-1,iconRequest=-1,saveRequest=-1,nativePickerRequest=-1;
    private NativePicker nativePick;
    private static final AtomicLong FILE_TOKENS=new AtomicLong();
    private static final ConcurrentHashMap<Long,NativeSelection> NATIVE_SELECTIONS=new ConcurrentHashMap<>();
    private static int requestCode(){return REQUESTS.getAndUpdate(n->n>=60000?100:n+1);}
    public static byte[] checkUpdate(String url) {
        try {
            java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
            c.setRequestProperty("Accept", "application/vnd.github+json");
            c.setRequestProperty("User-Agent", "CasioEmuMsvc-update-checker");
            c.setConnectTimeout(5000); c.setReadTimeout(10000);
            java.io.InputStream in = c.getInputStream(); java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[4096]; int n; while ((n = in.read(buffer)) >= 0) { if (out.size() + n > 1024 * 1024) throw new java.io.IOException("response too large"); out.write(buffer, 0, n); }
            in.close(); return out.toByteArray();
        } catch (Exception ex) { return null; }
    }

    private static String onlineIdentityPreferenceKey(String api) throws Exception {
        byte[] digest = MessageDigest.getInstance("SHA-256").digest(api.getBytes("UTF-8"));
        return Base64.encodeToString(digest, Base64.NO_WRAP | Base64.URL_SAFE);
    }
    private static String onlineTokenPreferenceKey(String api) throws Exception {
        return "token_" + onlineIdentityPreferenceKey(api);
    }
    private static SecretKey onlineIdentityKey() throws Exception {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        if (store.containsAlias(ONLINE_KEY_ALIAS)) {
            return ((KeyStore.SecretKeyEntry) store.getEntry(ONLINE_KEY_ALIAS, null)).getSecretKey();
        }
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(ONLINE_KEY_ALIAS,
                KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build());
        return generator.generateKey();
    }
    private static byte[] loadOnlineSecret(String preferenceKey) throws Exception {
        Context activity = appContext;
        String encoded = activity.getSharedPreferences(ONLINE_PREFS, Context.MODE_PRIVATE)
                .getString(preferenceKey, null);
        if (encoded == null) return null;
        byte[] stored = Base64.decode(encoded, Base64.NO_WRAP);
        if (stored.length < 13) return null;
        byte[] iv = new byte[12];
        System.arraycopy(stored, 0, iv, 0, iv.length);
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.DECRYPT_MODE, onlineIdentityKey(), new GCMParameterSpec(128, iv));
        cipher.updateAAD(preferenceKey.getBytes(StandardCharsets.UTF_8));
        return cipher.doFinal(stored, iv.length, stored.length - iv.length);
    }
    private static boolean saveOnlineSecret(String preferenceKey, byte[] value) throws Exception {
        Context activity = appContext;
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.ENCRYPT_MODE, onlineIdentityKey());
        cipher.updateAAD(preferenceKey.getBytes(StandardCharsets.UTF_8));
        byte[] iv = cipher.getIV();
        byte[] encrypted = cipher.doFinal(value);
        byte[] stored = new byte[iv.length + encrypted.length];
        System.arraycopy(iv, 0, stored, 0, iv.length);
        System.arraycopy(encrypted, 0, stored, iv.length, encrypted.length);
        return activity.getSharedPreferences(ONLINE_PREFS, Context.MODE_PRIVATE).edit()
                .putString(preferenceKey, Base64.encodeToString(stored, Base64.NO_WRAP))
                .commit();
    }
    public static byte[] loadOnlineDeviceIdentity(String api) {
        try {
            return loadOnlineSecret(onlineIdentityPreferenceKey(api));
        } catch (Exception error) {
            Log.e(TAG, "Failed to load online device identity", error);
            return null;
        }
    }
    public static boolean saveOnlineDeviceIdentity(String api, byte[] value) {
        try {
            return saveOnlineSecret(onlineIdentityPreferenceKey(api), value);
        } catch (Exception error) {
            Log.e(TAG, "Failed to save online device identity", error);
            return false;
        }
    }
    public static String loadOnlineToken(String api) {
        try {
            byte[] value = loadOnlineSecret(onlineTokenPreferenceKey(api));
            return value == null ? null : new String(value, StandardCharsets.UTF_8);
        } catch (Exception error) {
            Log.e(TAG, "Failed to load online token", error);
            return null;
        }
    }
    public static boolean saveOnlineToken(String api, String token) {
        try {
            return saveOnlineSecret(onlineTokenPreferenceKey(api), token.getBytes(StandardCharsets.UTF_8));
        } catch (Exception error) {
            Log.e(TAG, "Failed to save online token", error);
            return false;
        }
    }
    public static void clearOnlineToken(String api) {
        try {
            Context activity = appContext;
            activity.getSharedPreferences(ONLINE_PREFS, Context.MODE_PRIVATE).edit()
                    .remove(onlineTokenPreferenceKey(api)).apply();
        } catch (Exception error) {
            Log.e(TAG, "Failed to clear online token", error);
        }
    }
    public static byte[] onlineApiRequest(String url, String body, String[] headers, String userAgent) {
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setRequestMethod("POST");
            connection.setInstanceFollowRedirects(false);
            connection.setConnectTimeout(10000);
            connection.setReadTimeout(30000);
            connection.setDoOutput(true);
            connection.setRequestProperty("User-Agent", userAgent);
            for (String header : headers) {
                int separator = header.indexOf(':');
                if (separator > 0) connection.setRequestProperty(header.substring(0, separator), header.substring(separator + 1).trim());
            }
            byte[] request = body.getBytes("UTF-8");
            connection.setFixedLengthStreamingMode(request.length);
            try (OutputStream output = connection.getOutputStream()) { output.write(request); }
            int status = connection.getResponseCode();
            InputStream input = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            ByteArrayOutputStream response = new ByteArrayOutputStream();
            response.write(status & 0xff);
            response.write((status >> 8) & 0xff);
            response.write((status >> 16) & 0xff);
            response.write((status >> 24) & 0xff);
            String metadataJson = "{" +
                    "\"contentType\":" + JSONObject.quote(connection.getHeaderField("Content-Type")) + "," +
                    "\"keyId\":" + JSONObject.quote(connection.getHeaderField("X-CasioEmu-Server-Key-Id")) + "," +
                    "\"timestamp\":" + JSONObject.quote(connection.getHeaderField("X-CasioEmu-Server-Timestamp")) + "," +
                    "\"signature\":" + JSONObject.quote(connection.getHeaderField("X-CasioEmu-Server-Signature")) + "}";
            byte[] metadata = metadataJson.getBytes(StandardCharsets.UTF_8);
            response.write(metadata.length & 0xff);
            response.write((metadata.length >> 8) & 0xff);
            response.write((metadata.length >> 16) & 0xff);
            response.write((metadata.length >> 24) & 0xff);
            response.write(metadata);
            if (input != null) {
                byte[] buffer = new byte[8192];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    if (count > MAX_ONLINE_RESPONSE_SIZE - (response.size() - 8 - metadata.length))
                        throw new IOException("Online API response is too large");
                    response.write(buffer, 0, count);
                }
                input.close();
            }
            return response.toByteArray();
        } catch (Exception error) {
            Log.e(TAG, "Online API request failed", error);
            return null;
        } finally {
            if (connection != null) connection.disconnect();
        }
    }
    // Keep API 33 callback types out of the Activity's field descriptors so
    // loading Game itself remains compatible with Android 7–12.
    private Object backCallback;
    @androidx.annotation.RequiresApi(33)
    private static final class Api33Back {
        static Object register(Game game) {
            android.window.OnBackInvokedCallback callback=game::onBackPressed;
            game.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,callback);
            return callback;
        }
        static void unregister(Game game,Object callback) {
            game.getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback((android.window.OnBackInvokedCallback)callback);
        }
    }
    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        if(Build.VERSION.SDK_INT>=33)backCallback=Api33Back.register(this);
        appContext=getApplicationContext();
        current=new WeakReference<>(this);
        container=new FrameLayout(this);
        setContentView(container);
        WindowCompat.setDecorFitsSystemWindows(getWindow(),false);
        ViewCompat.setOnApplyWindowInsetsListener(container,(view,insets)->{
            Insets safe=insets.getInsets(WindowInsetsCompat.Type.systemBars() |
                WindowInsetsCompat.Type.displayCutout());
            view.setPadding(safe.left,safe.top,safe.right,safe.bottom);
            return insets;
        });
        ProgressBar progress=new ProgressBar(this);
        FrameLayout.LayoutParams center=new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,android.view.Gravity.CENTER);
        container.addView(progress,center);
        applyAppearance();
        if(saved!=null && trusted(Uri.parse(saved.getString("page",""))))lastUrl=saved.getString("page");
        if(saved!=null)REQUESTS.accumulateAndGet(saved.getInt("nextRequest",100),Math::max);
        readIntent(getIntent());
        String initialModel=pendingModel;
        pendingModel=null;
        HOST.execute(()->{
            try {
                if (!nativeRunning) {
                    dataDirectory=getExternalFilesDir(null);
                    if(dataDirectory==null)dataDirectory=getFilesDir();
                    internalDirectory=getFilesDir();
                    if(!dataDirectory.isDirectory()&&!dataDirectory.mkdirs())throw new IOException("Storage unavailable");
                    File models=new File(dataDirectory,"models");
                    if(!models.isDirectory()&&!models.mkdirs())throw new IOException("Models unavailable");
                    pluginDirectory=PluginPackages.discover(appContext);
                    android.system.Os.setenv("TMPDIR",getCacheDir().getAbsolutePath(),true);
                    nativeRunning=nativeCreate(utf8(dataDirectory.getAbsolutePath()),utf8(internalDirectory.getAbsolutePath()),
                        utf8(pluginDirectory.getAbsolutePath()));
                    if(!nativeRunning)throw new IOException("Native runtime unavailable");
                }
                // A cold shortcut has no mounted launcher to receive emu-shortcut.
                // Load one document so navigation cannot invalidate its pending IPC.
                String initialUrl=initialModel==null?"":shortcutUrl(initialModel);
                MAIN.post(()->{
                    if(destroyed)return;
                    nativeForeground(foreground);
                    createWebView(initialUrl.isEmpty()?lastUrl:ORIGIN+initialUrl);
                    if(initialModel!=null&&initialUrl.isEmpty())
                        Toast.makeText(this,RuntimeText.get(this,"StartupUI.ModelUnavailable"),Toast.LENGTH_SHORT).show();
                    consumeIntent();
                });
            }catch(Exception failure){MAIN.post(()->showFatal(RuntimeText.get(this,"StartupUI.RuntimeFailed")));}
        });
    }
    private void showFatal(String message) {showFatal(message,null);}
    private void showFatal(String message,Runnable settings) {
        if(destroyed)return;
        container.removeAllViews();
        LinearLayout content=new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(android.view.Gravity.CENTER);
        int padding=Math.round(24*getResources().getDisplayMetrics().density);
        content.setPadding(padding,padding,padding,padding);
        TextView explanation=new TextView(this);
        explanation.setText(message);explanation.setGravity(android.view.Gravity.CENTER);
        explanation.setTextColor(darkAppearance()?0xffffffff:0xff172624);
        content.addView(explanation,new LinearLayout.LayoutParams(-1,-2));
        if(settings!=null){
            Button action=new Button(this);
            action.setText(RuntimeText.get(this,"Web.Settings"));
            action.setOnClickListener(view->settings.run());
            content.addView(action,new LinearLayout.LayoutParams(-2,-2));
        }
        container.addView(content,new FrameLayout.LayoutParams(-1,-1));
    }
    private void openWebViewSettings(String provider) {
        // Do not assume Google Play, Chrome, or any specific provider package.
        // Open only system settings, and only in response to the user's button.
        if(provider!=null)try {
            startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,Uri.fromParts("package",provider,null)));
            return;
        }catch(android.content.ActivityNotFoundException | SecurityException ignored){}
        try {startActivity(new Intent(Settings.ACTION_MANAGE_APPLICATIONS_SETTINGS));}
        catch(android.content.ActivityNotFoundException | SecurityException ignored) {
            try {startActivity(new Intent(Settings.ACTION_SETTINGS));}
            catch(android.content.ActivityNotFoundException | SecurityException unavailable){}
        }
    }
    private void showWebViewProblem(String message,String provider) {
        showFatal(message,()->openWebViewSettings(provider));
    }
    private boolean systemDark() {
        return (getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)==Configuration.UI_MODE_NIGHT_YES;
    }
    private boolean darkAppearance() {
        String theme=getSharedPreferences("frontend",MODE_PRIVATE).getString("theme","system");
        return theme.equals("dark") || (theme.equals("system") && systemDark());
    }
    private void applyAppearance() {
        boolean dark=darkAppearance();
        int background=dark?0xff111816:0xfff5f7f6;
        container.setBackgroundColor(background);
        if(web!=null)web.setBackgroundColor(background);
        if(container.getChildAt(0) instanceof ProgressBar)
            ((ProgressBar)container.getChildAt(0)).setIndeterminateTintList(
                android.content.res.ColorStateList.valueOf(dark?0xff75d8c4:0xff176f61));
        WindowInsetsControllerCompat controller=WindowCompat.getInsetsController(getWindow(),container);
        getWindow().setStatusBarColor(android.graphics.Color.TRANSPARENT);
        if(Build.VERSION.SDK_INT>=26)getWindow().setNavigationBarColor(android.graphics.Color.TRANSPARENT);
        controller.setAppearanceLightStatusBars(!dark);
        controller.setAppearanceLightNavigationBars(!dark);
        controller.show(WindowInsetsCompat.Type.systemBars());
    }
    private String clipboardText() {
        try {
            ClipboardManager clipboard=getSystemService(ClipboardManager.class);
            ClipData clip=clipboard!=null ? clipboard.getPrimaryClip() : null;
            // Never resolve a clipboard URI or launch an Intent.
            CharSequence text=clip!=null && clip.getItemCount()>0 ? clip.getItemAt(0).getText() : null;
            return text!=null ? text.toString() : null;
        } catch(SecurityException ignored){return null;}
    }
    private void sendSystemTheme() {
        if(web!=null)web.evaluateJavascript("window.dispatchEvent(new CustomEvent('emu-system-theme',{detail:"+systemDark()+"}))",null);
    }
    private final android.util.LruCache<String,NativeResource> panels=new android.util.LruCache<String,NativeResource>(12*1024*1024) {
        @Override protected int sizeOf(String key,NativeResource image){return image.body.length;}
    };
    private static boolean trusted(Uri uri) {
        return uri!=null && "https".equals(uri.getScheme()) &&
            "appassets.androidplatform.net".equals(uri.getHost()) && uri.getUserInfo()==null &&
            (uri.getPort()==-1 || uri.getPort()==443);
    }
    private static boolean trusted(String url){return url!=null&&trusted(Uri.parse(url));}

    private WebResourceResponse asset(String path) {
        if(path.isEmpty() || path.equals("emu") || path.equals("emu/") ||
            path.equals("debugger") || path.equals("debugger/"))path="index.html";
        if(path.length()>2048 || path.startsWith("/") || path.contains("..") || path.contains("\\") ||
            path.contains(":") || path.contains("%") || path.contains("\0"))return missing(404);
        String mime="application/octet-stream";
        String ext=path.substring(Math.max(0,path.lastIndexOf('.')+1));
        switch(ext) {
            case "html": mime="text/html";break;
            case "js":case "mjs":mime="text/javascript";break;
            case "css":mime="text/css";break;
            case "json":mime="application/json";break;
            case "svg":mime="image/svg+xml";break;
            case "png":mime="image/png";break;
            case "jpg":case "jpeg":mime="image/jpeg";break;
            case "webp":mime="image/webp";break;
            case "ico":mime="image/x-icon";break;
            case "woff":mime="font/woff";break;
            case "woff2":mime="font/woff2";break;
            case "ttf":mime="font/ttf";break;
            case "wasm":mime="application/wasm";break;
            case "txt":mime="text/plain";break;
        }
        try {
            Map<String,String> headers=new HashMap<>();
            headers.put("Cache-Control",path.equals("index.html")?"no-store":"no-cache");
            if(path.equals("index.html"))headers.put("Content-Security-Policy","frame-src 'none'; object-src 'none'");
            return new WebResourceResponse(mime,null,200,"OK",headers,getAssets().open("web/"+path));
        }catch(IOException failure){return missing(404);}
    }
    private static WebResourceResponse missing(int code) {
        return new WebResourceResponse("text/plain","UTF-8",code,code==403?"Forbidden":"Not Found",
            Collections.singletonMap("Cache-Control","no-store"),new ByteArrayInputStream(new byte[0]));
    }
    private void invalidateDocument() {
        if(proxy!=null)retired.add(proxy);
        proxy=null;cancelDownload(false);
        if(chooser!=null){chooser.onReceiveValue(null);chooser=null;}
        if(iconChoice!=null){iconChoice.complete("");iconChoice=null;}
        cancelNativeFiles();
        document=DOCUMENTS.incrementAndGet();
        nativeDocument(document);
    }
    private void createWebView(String url) {
        String provider=null;
        try {
            PackageInfo installed=WebViewCompat.getCurrentWebViewPackage(this);
            if(installed!=null)provider=installed.packageName;
            if(installed==null || !WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER)) {
                Log.w(TAG,"No compatible Android WebView provider");
                showWebViewProblem(RuntimeText.get(this,"Android.WebViewUpdate"),provider);return;
            }
            initializeWebView(url);
        }catch(RuntimeException | LinkageError failure){
            // WebView construction and AndroidX provider/bridge setup run on
            // MAIN, not on the HOST thread's native startup exception handler.
            Log.e(TAG,"Android WebView initialization failed",failure);
            if(web!=null){
                WebView failed=web;web=null;
                invalidateDocument();
                container.removeView(failed);
                try {failed.destroy();}catch(RuntimeException | LinkageError cleanup){Log.w(TAG,"Failed to dispose WebView",cleanup);}
            }
            showWebViewProblem(RuntimeText.get(this,"Android.WebViewFailed"),provider);
        }
    }
    private void initializeWebView(String url) {
        container.removeAllViews();
        web=new WebView(this);
        binaryMessages=WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_ARRAY_BUFFER);
        web.setOverScrollMode(View.OVER_SCROLL_NEVER);
        container.addView(web,new FrameLayout.LayoutParams(-1,-1));
        applyAppearance();
        WebSettings settings=web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(false);
        // SAF content URIs supplied by the system file chooser are supported.
        // Navigation/interception below never exposes arbitrary content URLs.
        settings.setAllowContentAccess(true);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        settings.setJavaScriptCanOpenWindowsAutomatically(false);
        settings.setSupportMultipleWindows(false);
        settings.setMediaPlaybackRequiresUserGesture(true);
        WebView.setWebContentsDebuggingEnabled(BuildConfig.DEBUG);
        WebViewAssetLoader loader=new WebViewAssetLoader.Builder().addPathHandler("/",this::asset).build();
        WebViewCompat.addWebMessageListener(web,"casioAndroid",Collections.singleton(ORIGIN),
            (view,message,sourceOrigin,mainFrame,reply)->{
                if(destroyed || view!=web || !mainFrame || !trusted(sourceOrigin) ||
                    message.getType()!=WebMessageCompat.TYPE_STRING || retired.contains(reply))return;
                if(proxy!=null && proxy!=reply)return;
                proxy=reply;
                String content=message.getData();
                if(content==null || content.length()>400000)return;
                if(content.equals("emu-close")){finish();return;}
                if(content.startsWith("paste-text:")){
                    String id=content.substring("paste-text:".length());
                    if(!id.matches("[0-9]{1,10}"))return;
                    view.evaluateJavascript("navigator.userActivation.isActive",active->{
                        if(destroyed || view!=web || proxy!=reply)return;
                        String text="true".equals(active) && view.hasWindowFocus()?clipboardText():null;
                        reply.postMessage("{\"type\":\"paste-text\",\"id\":"+id+",\"payload\":"+
                            (text==null?"null":JSONObject.quote(text))+"}");
                    });
                    return;
                }
                if(content.equals("key-vibration")) {
                    if(view.hasWindowFocus())nativeVibrate(100);
                    return;
                }
                if(content.startsWith("android-theme:")) {
                    String theme=content.substring("android-theme:".length());
                    if(theme.equals("dark") || theme.equals("light") || theme.equals("system")) {
                        getSharedPreferences("frontend",MODE_PRIVATE).edit().putString("theme",theme).apply();
                        applyAppearance();
                        sendSystemTheme();
                    }
                    return;
                }
                if(content.startsWith("android-locale:")) {
                    RuntimeText.setLocale(this,content.substring("android-locale:".length()));
                    return;
                }
                if(content.startsWith("android-packet:")) {
                    try {
                        String[] parts=content.substring(15).split(":",-1);
                        if(parts.length==2)nativePacket(document,Integer.parseUnsignedInt(parts[0]),Integer.parseUnsignedInt(parts[1]));
                    }
                    catch(NumberFormatException ignored){}
                    return;
                }
                if(content.startsWith("android-save:")) {receiveDownload(content.substring(13));return;}
                nativeMessage(document,utf8(content));
            });
        web.setWebViewClient(new WebViewClient(){
            @Override public boolean shouldOverrideUrlLoading(WebView view,WebResourceRequest request) {
                if(trusted(request.getUrl()))return false;
                if(request.isForMainFrame())openExternal(request.getUrl());
                return true;
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView view,WebResourceRequest request) {
                Uri uri=request.getUrl();
                if(!trusted(uri))return missing(403);
                if(!"GET".equals(request.getMethod()))return missing(403);
                String path=uri.getPath();
                if(path==null)return missing(404);
                if(path.startsWith("/api/")) {
                    String revision=Optional.ofNullable(uri.getQueryParameter("v")).orElse("");
                    boolean local=path.startsWith("/api/local/models/") && path.endsWith("/panel") && !revision.isEmpty();
                    String key=path+"?v="+revision;
                    NativeResource resource=local?panels.get(key):null;
                    if(resource==null){
                        resource=nativePanel(utf8(path),utf8(revision));
                        if(local && resource!=null && resource.status==200 && resource.body.length<=panels.maxSize())
                            panels.put(key,resource);
                    }
                    if(resource==null || resource.status!=200)return missing(resource!=null&&resource.status==403?403:404);
                    return new WebResourceResponse(resource.mime,null,200,"OK",Collections.singletonMap("Cache-Control",local?"private, max-age=31536000, immutable":"no-store"),
                        new ByteArrayInputStream(resource.body));
                }
                WebResourceResponse response=loader.shouldInterceptRequest(uri);
                return response==null?missing(404):response;
            }
            // createWebView already allocated the first document before loadUrl.
            // Its first bridge message may arrive before onPageStarted.
            private boolean firstPage=true;
            @Override public void onPageStarted(WebView view,String url,Bitmap favicon) {
                if(view!=web || !trusted(url))return;
                lastUrl=url;
                if(!firstPage)invalidateDocument();
                firstPage=false;
            }
            @Override public void doUpdateVisitedHistory(WebView view,String url,boolean reload) {
                if(view==web && trusted(url))lastUrl=url;
            }
            @Override public void onPageFinished(WebView view,String url) {
                if(view==web && trusted(url))lastUrl=url;
            }
            @Override public void onReceivedError(WebView view,WebResourceRequest request,WebResourceError error) {
                if(view==web)nativeWebError(request.isForMainFrame(),error.getErrorCode());
            }
            @Override public void onReceivedHttpError(WebView view,WebResourceRequest request,WebResourceResponse response) {
                if(view==web)nativeWebError(request.isForMainFrame(),response.getStatusCode());
            }
            @Override public boolean onRenderProcessGone(WebView view,RenderProcessGoneDetail gone) {
                if(view!=web)return true;
                invalidateDocument();
                container.removeView(view);view.destroy();web=null;
                long now=android.os.SystemClock.elapsedRealtime();
                boolean closing=destroyed || isFinishing();
                boolean repeated=lastRendererLoss>=0 && now-lastRendererLoss<10_000;
                nativeRendererExited(gone.didCrash(),closing,repeated);
                if(closing)return true;
                if(repeated) {
                    showFatal(RuntimeText.get(Game.this,"StartupUI.RuntimeFailed"));
                } else {
                    lastRendererLoss=now;
                    createWebView(lastUrl);
                }
                return true;
            }
        });
        web.setWebChromeClient(new WebChromeClient(){
            @Override public boolean onJsConfirm(WebView view,String url,String message,JsResult result) {
                if(view!=web || destroyed || !trusted(url)){result.cancel();return true;}
                new android.app.AlertDialog.Builder(Game.this,darkAppearance()
                    ?android.R.style.Theme_Material_Dialog_Alert:android.R.style.Theme_Material_Light_Dialog_Alert)
                    .setMessage(message)
                    .setPositiveButton(android.R.string.ok,(dialog,which)->result.confirm())
                    .setNegativeButton(android.R.string.cancel,(dialog,which)->result.cancel())
                    .setOnCancelListener(dialog->result.cancel()).show();
                return true;
            }
            @Override public boolean onShowFileChooser(WebView view,ValueCallback<Uri[]> callback,FileChooserParams params) {
                if(view!=web||destroyed||chooser!=null||chooserRequest!=-1||nativePickerRequest!=-1||nativePick!=null){callback.onReceiveValue(null);return true;}
                chooser=callback;chooserRequest=requestCode();
                choosingDirectory=Arrays.asList(params.getAcceptTypes()).contains("application/x-emu-model-directory");
                Intent intent=choosingDirectory?new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE):
                    new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE)
                        .putExtra(Intent.EXTRA_ALLOW_MULTIPLE,params.getMode()==FileChooserParams.MODE_OPEN_MULTIPLE);
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                try {startActivityForResult(intent,chooserRequest);}
                catch(Exception failure){chooser=null;chooserRequest=-1;callback.onReceiveValue(null);}
                return true;
            }
            @Override public boolean onCreateWindow(WebView view,boolean dialog,boolean userGesture,android.os.Message result) {
                // A phone uses the existing same-tab path, not independent desktop windows.
                return false;
            }
        });
        invalidateDocument();
        web.loadUrl(trusted(url)?url:ORIGIN+"/");
        if(!foreground)web.onPause();
    }
    static void deliverNative(long id,byte[] value) {
        MAIN.post(()->{
            Game game=current.get();
            if(game!=null && game.document==id && game.proxy!=null && !game.destroyed)
                game.proxy.postMessage(text(value));
        });
    }
    static void deliverNativePacket(long id,int channel,int nonce,byte[] value) {
        MAIN.post(()->{
            Game game=current.get();
            if(game==null || game.document!=id || game.proxy==null || game.destroyed)return;
            try {
                if(value!=null && game.binaryMessages) {
                    game.proxy.postMessage(value);return;
                }
            }catch(RuntimeException ignored){}
            game.proxy.postMessage("{\"type\":\"android-packet-unavailable\",\"id\":"+Integer.toUnsignedString(channel)+",\"nonce\":"+Integer.toUnsignedString(nonce)+"}");
        });
    }
    private boolean openExternal(Uri url) {
        if(url==null || !("https".equals(url.getScheme()) || "http".equals(url.getScheme())))return false;
        try {startActivity(new Intent(Intent.ACTION_VIEW,url));return true;}
        catch(Exception failure){return false;}
    }
    static boolean openExternalFromNative(byte[] value) {
        Game game=current.get();
        // The shared native authorization flow has checked the pending provider URL.
        if(game==null||game.destroyed)return false;
        CompletableFuture<Boolean> result=new CompletableFuture<>();
        MAIN.post(()->result.complete(!game.destroyed&&game.openExternal(Uri.parse(text(value)))));
        try{return result.get(5,TimeUnit.SECONDS);}catch(Exception failure){return false;}
    }
    private void readIntent(Intent intent) {
        if(intent==null)return;
        if(Intent.ACTION_VIEW.equals(intent.getAction())) {
            Uri uri=intent.getData();
            if(uri!=null && "u8emu".equalsIgnoreCase(uri.getScheme()) &&
                "online-auth".equalsIgnoreCase(uri.getHost())) {
                pendingGrant=Optional.ofNullable(uri.getQueryParameter("approval_grant")).orElse("");
                setIntent(new Intent(Intent.ACTION_MAIN));
            }
        }
        String model=intent.getStringExtra("model_path");
        if(model!=null && !model.isEmpty()){pendingModel=model;intent.removeExtra("model_path");}
    }
    private String shortcutUrl(String folder) {
        File path=new File(folder);
        if(!path.isAbsolute())path=new File(dataDirectory,folder);
        String id=text(nativeShortcut(utf8(path.getAbsolutePath())));
        return id.isEmpty()?"":"/emu/#?id="+Uri.encode(id);
    }
    private void consumeIntent() {
        if(web==null)return;
        if(pendingGrant!=null){nativeApproval(utf8(pendingGrant));pendingGrant=null;}
        if(pendingModel!=null) {
            String folder=pendingModel;pendingModel=null;
            HOST.execute(()->{
                String url=shortcutUrl(folder);
                MAIN.post(()->{
                    if(destroyed || web==null)return;
                    if(!url.isEmpty()) {
                        web.evaluateJavascript("window.dispatchEvent(new CustomEvent('emu-shortcut',{cancelable:true,detail:"+JSONObject.quote(url)+"}))",
                            result->{if("true".equals(result)&&web!=null)web.loadUrl(ORIGIN+url);});
                    }
                    else Toast.makeText(this,RuntimeText.get(this,"StartupUI.ModelUnavailable"),Toast.LENGTH_SHORT).show();
                });
            });
        }
    }
    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);setIntent(intent);readIntent(intent);consumeIntent();
    }
    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);out.putString("page",lastUrl);
        out.putInt("nextRequest",REQUESTS.get());
    }
    @Override protected void onResume() {
        super.onResume();foreground=true;nativeForeground(true);
        if(web!=null){web.onResume();web.evaluateJavascript("window.dispatchEvent(new Event('emu-foreground'))",null);}
        if(container!=null){applyAppearance();sendSystemTheme();}
    }
    @Override protected void onPause() {
        foreground=false;nativeForeground(false);
        if(web!=null){
            WebView view=web;
            Runnable pause=()->{if(!foreground&&web==view)view.onPause();};
            view.evaluateJavascript("window.dispatchEvent(new Event('emu-background'))",ignored->pause.run());
            // A stalled renderer must not keep native media alive in background.
            MAIN.postDelayed(pause,250);
        }
        super.onPause();
    }
    @Override public void onConfigurationChanged(Configuration config){super.onConfigurationChanged(config);applyAppearance();sendSystemTheme();}
    @Override public void onBackPressed() {
        if(web==null){finish();return;}
        WebView source=web;
        source.evaluateJavascript("window.dispatchEvent(new Event('emu-back',{cancelable:true}))",result->{
            if(!"true".equals(result)||destroyed||web!=source)return;
            if(Uri.parse(lastUrl).getPath().startsWith("/emu")||Uri.parse(lastUrl).getPath().startsWith("/debugger"))
                web.loadUrl(ORIGIN+"/");
            else finish();
        });
    }
    @Override protected void onDestroy() {
        destroyed=true;
        if(Build.VERSION.SDK_INT>=33&&backCallback!=null)Api33Back.unregister(this,backCallback);
        if(chooser!=null){chooser.onReceiveValue(null);chooser=null;}
        if(iconChoice!=null){iconChoice.complete("");iconChoice=null;}
        cancelDownload(false);cancelNativeFiles();
        if(web!=null){container.removeView(web);web.destroy();web=null;}
        if(current.get()==this) {
            nativeDocument(0);
            current=new WeakReference<>(null);
            if(!isChangingConfigurations())HOST.execute(()->{
                if(nativeRunning){nativeDestroy();nativeRunning=false;}
                if(WorkerConnection.idle())PluginPackages.deleteGenerated(pluginDirectory);
            });
        }
        super.onDestroy();
    }
    static void nativeVibrate(long milliseconds) {
        Context context=appContext;if(context==null)return;
        Vibrator vibrator=(Vibrator)context.getSystemService(Context.VIBRATOR_SERVICE);
        if(vibrator!=null && vibrator.hasVibrator())vibrator.vibrate(milliseconds);
    }
    static boolean launchWorkerFromNative(int input,int output,long token,byte[] id,byte[] logs) {
        return WorkerConnection.launch(input,output,token,id,logs);
    }
    static void cancelWorkerFromNative(long token){WorkerConnection.cancel(token);}
    static byte[] pickShortcutIconFromNative() {
        Game game=current.get();if(game==null||game.destroyed)return new byte[0];
        CompletableFuture<String> result=new CompletableFuture<>();
        MAIN.post(()->{
            if(game.destroyed || game.iconRequest!=-1||game.nativePickerRequest!=-1||game.nativePick!=null){result.complete("");return;}
            game.iconChoice=result;game.iconRequest=requestCode();
            try {game.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType("image/*")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION),game.iconRequest);}
            catch(Exception failure){game.iconChoice=null;game.iconRequest=-1;result.complete("");}
        });
        try{return utf8(result.get(100,TimeUnit.SECONDS));}
        catch(Exception failure){MAIN.post(()->{if(game.iconChoice==result)game.iconChoice=null;});return new byte[0];}
    }
    public static final class ShortcutPinned extends android.content.BroadcastReceiver {
        @Override public void onReceive(Context context,Intent intent) {
            Toast.makeText(context,RuntimeText.get(context,"StartupUI.ShortcutCreated"),Toast.LENGTH_SHORT).show();
        }
    }
    static boolean pinShortcutFromNative(byte[] folder,byte[] name,byte[] icon) {
        Game game=current.get();if(game==null||game.destroyed)return false;
        String modelPath=text(folder),label=text(name).trim(),image=text(icon);
        if(label.isEmpty())return false;
        Icon shortcutIcon=null;
        if(!image.isEmpty())try {
            Uri uri=Uri.parse(image);
            if(!"content".equals(uri.getScheme()))return false;
            BitmapFactory.Options bounds=new BitmapFactory.Options();bounds.inJustDecodeBounds=true;
            try(InputStream in=game.getContentResolver().openInputStream(uri)){BitmapFactory.decodeStream(in,null,bounds);}
            BitmapFactory.Options options=new BitmapFactory.Options();
            options.inSampleSize=1;
            while(Math.max(bounds.outWidth,bounds.outHeight)/options.inSampleSize>512)options.inSampleSize*=2;
            try(InputStream in=game.getContentResolver().openInputStream(uri)){
                Bitmap bitmap=BitmapFactory.decodeStream(in,null,options);
                if(bitmap!=null){
                    Bitmap scaled=Bitmap.createScaledBitmap(bitmap,192,192,true);
                    if(bitmap!=scaled)bitmap.recycle();
                    shortcutIcon=Icon.createWithBitmap(scaled);
                }
            }
            if(shortcutIcon==null)return false;
        }catch(Exception failure){return false;}
        final Icon finalIcon=shortcutIcon;
        CompletableFuture<Boolean> result=new CompletableFuture<>();
        MAIN.post(()->{
            try {
                if(game.destroyed){result.complete(false);return;}
                Intent launch=new Intent(game,Game.class).setAction(Intent.ACTION_MAIN)
                    .putExtra("model_path",modelPath)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TOP);
                if(Build.VERSION.SDK_INT>=26) {
                    ShortcutManager manager=game.getSystemService(ShortcutManager.class);
                    if(manager==null||!manager.isRequestPinShortcutSupported()){result.complete(false);return;}
                    Icon selected=finalIcon!=null?finalIcon:Icon.createWithResource(game,game.getApplicationInfo().icon);
                    // A true return only confirms dispatch. Only the launcher can confirm pinning.
                    android.app.PendingIntent pinned=android.app.PendingIntent.getBroadcast(game,requestCode(),
                        new Intent(game,ShortcutPinned.class),android.app.PendingIntent.FLAG_ONE_SHOT |
                        android.app.PendingIntent.FLAG_IMMUTABLE);
                    boolean accepted=manager.requestPinShortcut(new ShortcutInfo.Builder(game,"model_"+UUID.nameUUIDFromBytes(utf8(modelPath)))
                        .setShortLabel(label).setLongLabel(label).setIcon(selected).setIntent(launch).build(),pinned.getIntentSender());
                    if(!accepted)pinned.cancel();
                    result.complete(accepted);
                }else {
                    Intent install=new Intent("com.android.launcher.action.INSTALL_SHORTCUT")
                        .putExtra(Intent.EXTRA_SHORTCUT_NAME,label).putExtra(Intent.EXTRA_SHORTCUT_INTENT,launch)
                        .putExtra("duplicate",false).putExtra(Intent.EXTRA_SHORTCUT_ICON_RESOURCE,
                            Intent.ShortcutIconResource.fromContext(game,game.getApplicationInfo().icon));
                    game.sendBroadcast(install);
                    Toast.makeText(game,RuntimeText.get(game,"StartupUI.ShortcutRequested"),Toast.LENGTH_SHORT).show();
                    result.complete(true);
                }
            }catch(Exception failure){result.complete(false);}
        });
        try{return result.get(5,TimeUnit.SECONDS);}
        catch(Exception failure){return false;}
    }

    private static final int CHUNK=48*1024;
    // Direct native package I/O. The URI is never returned to the WebView.
    // Keep the actual provider descriptor alive in Java during a *borrowed*
    // native fd operation; no detach that would lose reliable close errors.
    private static final int EXPORT=1, OPEN_TEXT=2, RESTORE_TEXT=3;
    private static final String TEXT_URI="customTextUri";

    private static synchronized boolean storeTextUri(Uri uri){
        Context context=appContext;
        if(context==null)return false;
        android.content.SharedPreferences prefs=context.getSharedPreferences("frontend",MODE_PRIVATE);
        String previous=prefs.getString(TEXT_URI,null);
        String next=uri==null?null:uri.toString();
        if(java.util.Objects.equals(previous,next))return true;
        android.content.ContentResolver resolver=context.getContentResolver();
        int read=Intent.FLAG_GRANT_READ_URI_PERMISSION;
        if(uri!=null){
            try{resolver.takePersistableUriPermission(uri,read);}
            catch(RuntimeException unavailable){return false;}
        }
        if(!prefs.edit().putString(TEXT_URI,next).commit()){
            prefs.edit().putString(TEXT_URI,previous).apply();
            if(uri!=null)try{resolver.releasePersistableUriPermission(uri,read);}catch(SecurityException ignored){}
            return false;
        }
        if(previous!=null)try{resolver.releasePersistableUriPermission(Uri.parse(previous),read);}
        catch(SecurityException revoked){} // The provider may already have revoked it.
        return true;
    }
    static boolean rememberNativeFile(long token,boolean enabled){
        NativeSelection selection=NATIVE_SELECTIONS.get(token);
        return selection!=null&&selection.custom&&!selection.signal.isCanceled()&&
            storeTextUri(enabled?selection.uri:null);
    }

    private static final class NativePicker {
        final long document,request;
        final boolean save,custom,restore;
        final String suggested;
        final CancellationSignal signal=new CancellationSignal();
        NativePicker(long document,long request,int kind,String suggested){
            this.document=document;this.request=request;save=kind==EXPORT;this.suggested=suggested;
            restore=kind==RESTORE_TEXT;custom=restore||kind==OPEN_TEXT;
        }
    }
    private static final class NativeSelection {
        final long document;
        final Uri uri;
        final boolean save,custom;
        final CancellationSignal signal;
        NativeSelection(NativePicker picker,Uri uri){
            document=picker.document;save=picker.save;custom=picker.custom;signal=picker.signal;this.uri=uri;
        }
    }
    static final class NativeDocument {
        final int fd;
        final long offset,length;
        final ParcelFileDescriptor descriptor;
        final AssetFileDescriptor asset;
        final boolean save;
        boolean closed=false;
        NativeDocument(ParcelFileDescriptor descriptor,AssetFileDescriptor asset,boolean save){
            this.descriptor=descriptor;this.asset=asset;this.save=save;
            fd=descriptor.getFd();
            offset=asset==null?0:asset.getStartOffset();
            length=asset==null?-1:asset.getLength();
        }
        // Called once by the native background worker while the descriptor
        // object is still alive. Do not close the borrowed fd in C++.
        boolean finish(boolean success){
            if(closed)return true;closed=true;
            boolean ok=true;
            try {
                if(success&&!save&&descriptor.canDetectErrors())descriptor.checkError();
                if(!success&&save)descriptor.closeWithError("File write failed");
                else if(asset!=null)asset.close();
                else descriptor.close();
            }catch(Exception failure){
                ok=false;
                try{if(asset!=null)asset.close();else descriptor.close();}
                catch(Exception ignored){}
            }
            return ok;
        }
    }
    static void chooseNativeFile(long doc,long request,int kind,byte[] name){
        MAIN.post(()->{
            Game game=current.get();
            if(game==null||game.destroyed||game.document!=doc){nativeFileChosen(doc,request,0,new byte[0],0);return;}
            if(game.nativePickerRequest!=-1||game.nativePick!=null||game.chooserRequest!=-1||
                game.iconRequest!=-1||game.saveRequest!=-1||game.download!=null){
                nativeFileChosen(doc,request,0,new byte[0],-1);return;
            }
            NativePicker picker=new NativePicker(doc,request,kind,text(name));
            if(picker.restore){
                String uri=game.getSharedPreferences("frontend",MODE_PRIVATE).getString(TEXT_URI,null);
                if(uri==null){nativeFileChosen(doc,request,0,new byte[0],0);return;}
                game.nativePick=picker;
                game.resolveSelection(picker,Uri.parse(uri));
                return;
            }
            boolean save=picker.save;
            game.nativePick=picker;game.nativePickerRequest=requestCode();
            Intent intent=new Intent(save?Intent.ACTION_CREATE_DOCUMENT:Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType(save&&picker.suggested.endsWith(".txt")?"text/plain":save?"application/octet-stream":"*/*")
                .addFlags(save?Intent.FLAG_GRANT_WRITE_URI_PERMISSION:Intent.FLAG_GRANT_READ_URI_PERMISSION);
            if(picker.custom)intent.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            if(save)intent.putExtra(Intent.EXTRA_TITLE,picker.suggested);
            try{game.startActivityForResult(intent,game.nativePickerRequest);}
            catch(Exception failure){
                game.nativePickerRequest=-1;game.nativePick=null;
                nativeFileChosen(doc,request,0,new byte[0],-1);
            }
        });
    }
    private static void cancelNativeSignal(CancellationSignal signal){
        // Provider cancellation can perform Binder work; never delay a WebView
        // navigation or Activity destruction on the UI thread.
        CompletableFuture.runAsync(()->{try{signal.cancel();}catch(Exception ignored){}});
    }
    private void cancelNativeFiles(){
        NativePicker picker=nativePick;nativePick=null;
        if(picker!=null){
            cancelNativeSignal(picker.signal);
            nativeFileChosen(picker.document,picker.request,0,new byte[0],0);
        }
        // Do not recycle the requestCode before a pending system result is
        // consumed; it cannot be mistaken for a newer document's picker.
        long id=document;
        NATIVE_SELECTIONS.forEach((token,selection)->{
            if(selection.document==id&&NATIVE_SELECTIONS.remove(token,selection))cancelNativeSignal(selection.signal);
        });
    }
    static void releaseNativeFile(long token){
        NativeSelection selection=NATIVE_SELECTIONS.remove(token);
        if(selection!=null)cancelNativeSignal(selection.signal);
    }
    static NativeDocument openNativeFile(long token,boolean save){
        NativeSelection selection=NATIVE_SELECTIONS.get(token);
        if(selection==null||selection.save!=save||appContext==null||selection.signal.isCanceled())return null;
        ParcelFileDescriptor descriptor=null;
        AssetFileDescriptor asset=null;
        try{
            if(save)descriptor=appContext.getContentResolver().openFileDescriptor(selection.uri,"wt",selection.signal);
            else{
                asset=appContext.getContentResolver().openAssetFileDescriptor(selection.uri,"r",selection.signal);
                if(asset!=null)descriptor=asset.getParcelFileDescriptor();
            }
            if(descriptor==null)throw new IOException("No selected document descriptor");
            selection.signal.throwIfCanceled();
            return new NativeDocument(descriptor,asset,save);
        }catch(Exception failure){
            try{if(asset!=null)asset.close();else if(descriptor!=null)descriptor.close();}
            catch(IOException ignored){}
            return null;
        }
    }
    private void finishNativePicker(int result,Intent data){
        nativePickerRequest=-1;
        NativePicker picker=nativePick;
        if(picker==null)return;
        if(result!=RESULT_OK||data==null||data.getData()==null){
            nativePick=null;
            nativeFileChosen(picker.document,picker.request,0,new byte[0],0);return;
        }
        resolveSelection(picker,data.getData());
    }
    private void resolveSelection(NativePicker picker,Uri uri){
        FILES.execute(()->{
            String fallback=picker.custom?"custom.txt":"model.package";
            String display=picker.save?picker.suggested:fallback;
            try(android.database.Cursor cursor=getContentResolver().query(uri,
                    new String[]{OpenableColumns.DISPLAY_NAME},null,null,null,picker.signal)){
                if(cursor!=null&&cursor.moveToFirst()&&!cursor.isNull(0)){
                    String value=cursor.getString(0);
                    if(value!=null&&!value.isEmpty())display=value;
                }
            }catch(Exception ignored){}
            int split=Math.max(display.lastIndexOf('/'),display.lastIndexOf('\\'));
            String normalized=display.substring(split+1).replaceAll("[\\p{Cntrl}]","_");
            if(normalized.length()>512)normalized=normalized.substring(0,512);
            String name=normalized.isEmpty()?fallback:normalized;
            // Drop the previous grant before requesting persistence for the new selection. Cancel keeps it.
            boolean ready=!picker.custom||picker.restore||(!picker.signal.isCanceled()&&storeTextUri(null));
            MAIN.post(()->{
                if(nativePick!=picker||destroyed||document!=picker.document||picker.signal.isCanceled())return;
                nativePick=null;
                if(!ready){nativeFileChosen(picker.document,picker.request,0,new byte[0],-1);return;}
                long token=FILE_TOKENS.incrementAndGet();
                NATIVE_SELECTIONS.put(token,new NativeSelection(picker,uri));
                nativeFileChosen(picker.document,picker.request,token,utf8(name),1);
            });
        });
    }

    private static final class Download {
        final long document;final int id;final long size;long written;
        OutputStream out;volatile boolean cancelled=false;
        Download(long document,int id,long size){this.document=document;this.id=id;this.size=size;}
    }
    private void downloadReply(Download operation,String type) {
        if(document==operation.document && proxy!=null && !destroyed)
            proxy.postMessage("{\"type\":\""+type+"\",\"id\":"+Integer.toUnsignedString(operation.id)+"}");
    }
    private void cancelDownload(boolean notify) {
        Download operation=download;download=null;
        if(operation==null)return;
        operation.cancelled=true;
        FILES.execute(()->{try{if(operation.out!=null)operation.out.close();}catch(IOException ignored){}});
        if(notify)downloadReply(operation,"android-save-cancel");
    }
    private void failDownload(Download operation) {
        if(download==operation){cancelDownload(false);downloadReply(operation,"android-save-failed");}
    }
    private void completeDownload(Download operation) {
        if(download==operation){download=null;downloadReply(operation,"android-save-done");}
    }
    private void receiveDownload(String message) {
        try {
            JSONObject request=new JSONObject(message);
            int id=(int)request.getLong("id");
            switch(request.getString("type")) {
                case "open":{
                    if(download!=null||saveRequest!=-1||nativePickerRequest!=-1||nativePick!=null) {
                        proxy.postMessage("{\"type\":\"android-save-failed\",\"id\":"+Integer.toUnsignedString(id)+"}");
                        return;
                    }
                    long length=request.getLong("length");
                    String name=request.getString("name"),mime=request.getString("mime");
                    download=new Download(document,id,length);
                    if(length<0||name.isEmpty()||name.length()>512){failDownload(download);return;}
                    Intent intent=new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType(mime.isEmpty()?"application/octet-stream":mime)
                        .putExtra(Intent.EXTRA_TITLE,name).addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                    saveRequest=requestCode();
                    try{startActivityForResult(intent,saveRequest);downloadReply(download,"android-save-picking");}
                    catch(Exception failure){saveRequest=-1;failDownload(download);}
                    break;
                }
                case "chunk":{
                    Download operation=download;
                    if(operation==null || operation.id!=id || operation.document!=document)return;
                    String raw=request.getString("payload");
                    if(raw.length()>CHUNK*4/3+4){failDownload(operation);return;}
                    byte[] data=Base64.decode(raw,Base64.DEFAULT);
                    long offset=request.getLong("offset");
                    FILES.execute(()->{
                        try {
                            if(operation.cancelled)return;
                            if(operation.out==null || offset!=operation.written || data.length!=Math.min(CHUNK,operation.size-offset))
                                throw new IOException("Invalid transfer chunk");
                            operation.out.write(data);operation.written+=data.length;
                            if(operation.written==operation.size) {
                                operation.out.close();operation.out=null;
                                MAIN.post(()->completeDownload(operation));
                            }else MAIN.post(()->downloadReply(operation,"android-save-ack"));
                        }catch(Exception failure){MAIN.post(()->failDownload(operation));}
                    });
                    break;
                }
                case "cancel": if(download!=null && download.id==id)cancelDownload(false);break;
                default:break;
            }
        }catch(Exception failure){if(download!=null)failDownload(download);}
    }
    // WebView does not expose webkitdirectory. Pass SAF document URIs to
    // the file input, and carry the relative names separately for nested assets.
    private void listModelFiles(Uri tree,String parent,String prefix,List<Uri> files,List<String> paths,int depth) throws IOException {
        if(depth>8)throw new IOException("Model directory nesting limit");
        Uri children=DocumentsContract.buildChildDocumentsUriUsingTree(tree,parent);
        String[] fields={DocumentsContract.Document.COLUMN_DOCUMENT_ID,DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                         DocumentsContract.Document.COLUMN_MIME_TYPE};
        try(android.database.Cursor cursor=getContentResolver().query(children,fields,null,null,null)){
            if(cursor==null)throw new IOException("Cannot list model directory");
            while(cursor.moveToNext()){
                String id=cursor.getString(0),name=cursor.getString(1);
                if(name==null||name.equals(".")||name.equals("..")||name.contains("/"))continue;
                String path=prefix+name;
                if(DocumentsContract.Document.MIME_TYPE_DIR.equals(cursor.getString(2))){
                    listModelFiles(tree,id,path+"/",files,paths,depth+1);
                }else{
                    if(files.size()>=128)throw new IOException("Too many model files");
                    files.add(DocumentsContract.buildDocumentUriUsingTree(tree,id));
                    paths.add(path);
                }
            }
        }
    }
    private void chooseModelDirectory(Uri tree,ValueCallback<Uri[]> callback){
        long current=document;
        FILES.execute(()->{
            List<Uri> files=new ArrayList<>();
            List<String> paths=new ArrayList<>();
            try{
                String id=DocumentsContract.getTreeDocumentId(tree);
                listModelFiles(tree,id,"",files,paths,0);
            }catch(Exception e){
                Log.w("CasioEmu","Failed to read model directory",e);
                files.clear();paths.clear();
            }
            runOnUiThread(()->{
                if(destroyed||current!=document||chooser!=callback)return;
                String names=new org.json.JSONArray(paths).toString();
                web.evaluateJavascript("window.dispatchEvent(new CustomEvent('emu-directory',{detail:"+names+"}))",ignored->{
                    if(destroyed||current!=document||chooser!=callback)return;
                    chooser=null;
                    callback.onReceiveValue(files.isEmpty()?null:files.toArray(new Uri[0]));
                });
            });
        });
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if(destroyed || request<0)return;
        if(request==nativePickerRequest) {
            finishNativePicker(result,data);
        }else if(request==chooserRequest) {
            chooserRequest=-1;
            ValueCallback<Uri[]> callback=chooser;
            if(callback==null)return;
            if(choosingDirectory&&result==RESULT_OK&&data!=null&&data.getData()!=null){
                chooseModelDirectory(data.getData(),callback);
                return;
            }
            chooser=null;
            if(result==RESULT_OK&&data!=null&&data.getClipData()!=null){
                android.content.ClipData clip=data.getClipData();
                Uri[] selected=new Uri[clip.getItemCount()];
                for(int i=0;i<selected.length;i++)selected[i]=clip.getItemAt(i).getUri();
                callback.onReceiveValue(selected);
            }else callback.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(result,data));
        }else if(request==iconRequest) {
            iconRequest=-1;
            CompletableFuture<String> choice=iconChoice;iconChoice=null;
            if(choice!=null)choice.complete(result==RESULT_OK && data!=null && data.getData()!=null?data.getData().toString():"");
        }else if(request==saveRequest) {
            saveRequest=-1;
            Download operation=download;
            if(operation==null)return;
            if(result!=RESULT_OK || data==null || data.getData()==null){cancelDownload(true);return;}
            Uri destination=data.getData();
            FILES.execute(()->{
                try {
                    if(operation.cancelled)return;
                    operation.out=getContentResolver().openOutputStream(destination,"w");
                    if(operation.out==null)throw new IOException("Unable to open output");
                    if(operation.size==0){operation.out.close();operation.out=null;MAIN.post(()->completeDownload(operation));}
                    else MAIN.post(()->downloadReply(operation,"android-save-ack"));
                }catch(Exception failure){MAIN.post(()->failDownload(operation));}
            });
        }
    }
}
