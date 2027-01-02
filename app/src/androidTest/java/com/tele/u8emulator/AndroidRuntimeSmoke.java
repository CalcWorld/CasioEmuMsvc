package com.tele.u8emulator;

import android.app.Instrumentation;
import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.Uri;
import android.content.pm.ActivityInfo;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebView;
import android.webkit.WebViewRenderProcess;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import androidx.webkit.WebViewFeature;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import static org.junit.Assert.*;

/** Real Activity/WebView/MessagePack/isolated worker smoke on a CI emulator.
 * The test APK contains only generated calculator fixtures and is exercised
 * on an offline emulator; the MCP requests are loopback only.
 */
@RunWith(AndroidJUnit4.class)
@org.junit.FixMethodOrder(org.junit.runners.MethodSorters.NAME_ASCENDING)
public class AndroidRuntimeSmoke {
    private final Instrumentation instrument=InstrumentationRegistry.getInstrumentation();
    private final Context target=instrument.getTargetContext();
    private Game activity;

    private void fixture(String name) throws Exception {
        File root=new File(target.getExternalFilesDir(null),"models/"+name);
        assertTrue(root.mkdirs()||root.isDirectory());
        for(String file:new String[]{"config.json","face.svg","test.bin"}){
            try(InputStream in=instrument.getContext().getAssets().open("models/"+name+"/"+file);
                FileOutputStream out=new FileOutputStream(new File(root,file))){
                byte[] b=new byte[8192];int n;while((n=in.read(b))!=-1)out.write(b,0,n);
            }
        }
    }
    private WebView findWeb(View view){
        if(view instanceof WebView)return (WebView)view;
        if(view instanceof ViewGroup){
            ViewGroup group=(ViewGroup)view;
            for(int i=0;i<group.getChildCount();i++){WebView found=findWeb(group.getChildAt(i));if(found!=null)return found;}
        }
        return null;
    }
    private String eval(String js) throws Exception {
        AtomicReference<String> result=new AtomicReference<>();
        CountDownLatch done=new CountDownLatch(1);
        instrument.runOnMainSync(()->{
            WebView view=findWeb(activity.getWindow().getDecorView());
            if(view==null){done.countDown();return;}
            view.evaluateJavascript(js,value->{result.set(value);done.countDown();});
        });
        if(!done.await(5,TimeUnit.SECONDS))throw new AssertionError("WebView evaluation timeout: "+js);
        return result.get();
    }
    private String webState() {
        // Capture only known controls/statuses in the synthetic fixture,
        // never full page HTML, input values, or application data.
        try {
            return eval("(()=>{const q=s=>document.querySelector(s),text=e=>e?.textContent?.trim().slice(0,240),m=q('[data-plugin=MCP]');return {path:location.pathname,dialogs:[...document.querySelectorAll('dialog[open]')].map(d=>({id:d.getAttribute('aria-labelledby'),heading:text(d.querySelector('h2')),busy:d.querySelector('[aria-busy=true]')!==null,buttons:[...d.querySelectorAll('button')].map(b=>({text:text(b),disabled:b.disabled}))})),mcp:m?{text:text(m),error:text(m.querySelector('[role=alert]')),pending:!!m.querySelector('.pending'),toggle:m.querySelector('.toggle')?.className}:null,toast:text(q('.operation-toast')),connection:text(q('.connection-message')),debug:!!q('aside.debug'),menu:!!q('.device-shell .menu'),zoom:!!q('.zoom-controls'),editor:document.activeElement?.matches('input.hex-cell')||false,visualHeight:window.visualViewport?.height,layoutHeight:innerHeight,documentFocus:document.hasFocus(),active:document.activeElement?.tagName,backEvents:window.testBackEvents??null,backTrace:window.testBackTrace}})()");
        } catch (Exception|AssertionError unavailable) {
            return "WebView state unavailable: "+unavailable.getMessage();
        }
    }
    private void waitJs(String predicate) throws Exception {
        long deadline=SystemClock.elapsedRealtime()+30000;
        while(SystemClock.elapsedRealtime()<deadline){
            if("true".equals(eval("Boolean("+predicate+")")))return;
            SystemClock.sleep(120);
        }
        throw new AssertionError("WebView did not satisfy: "+predicate+"; state="+webState()+"; "+focusState());
    }
    private void click(String selector) throws Exception {
        String q="document.querySelector("+JSONObject.quote(selector)+")";
        waitJs(q+"&&!"+q+".disabled");
        eval(q+".click()");
    }
    private void openDebugger() throws Exception {
        click(".device-menu[aria-expanded=false]");
        click(".device-shell .menu button[aria-expanded=false]");
        waitJs("document.querySelector('aside.debug')&&!document.querySelector('.device-shell .menu')");
    }
    private String card(String name) {
        return "[...document.querySelectorAll('article')].find(e=>e.querySelector('.folder')?.textContent.trim()==="+JSONObject.quote(name)+")";
    }
    private void launch(String name) throws Exception {
        waitJs("location.pathname==='/'&&"+card(name)+"?.querySelector('.primary:not(:disabled)')");
        eval(card(name)+".querySelector('.primary').click()");
        waitJs("location.pathname==='/emu/'&&!document.querySelector('.connection-message')&&document.querySelector('.machine img')?.naturalWidth&&document.querySelector('.lcd')");
        waitJs("window.casioAndroid&&typeof window.casioAndroid.onmessage==='function'");
        waitPanelSize();
        // Observe actual renderer ArrayBuffers (not hypothetical support from
        // the Android API). Keep the SDK's original callback and credit flow.
        eval("(()=>{window.__binary=0;window.__fallback=0;window.__invalidBinary=false;const host=casioAndroid;const receive=host.onmessage;host.onmessage=e=>{if(e.data instanceof ArrayBuffer){if(e.data.byteLength>8)window.__binary++;else window.__invalidBinary=true}else if(typeof e.data==='string'){try{const m=JSON.parse(e.data);if(m.type==='packet'&&typeof m.payload==='string')window.__fallback++}catch{}}receive(e)};return true})()");
        waitLcd(false);
        key("keydown");waitLcd(true);
        key("keyup");waitLcd(false);
        if(WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_ARRAY_BUFFER))
            waitJs("window.__binary>=2&&!window.__invalidBinary&&window.__fallback===0");
        else
            waitJs("window.__binary===0&&window.__fallback>=2");
    }
    private void waitPanelSize() throws Exception {
        // A decoded image and a working LCD canvas can both have zero CSS size.
        waitJs("(()=>{const stage=document.querySelector('.stage'),machine=document.querySelector('.machine');"
            +"if(!stage||!machine||getComputedStyle(machine).visibility!=='visible')return false;"
            +"const ratio=parseFloat(machine.style.aspectRatio),w=Math.min(stage.clientWidth,stage.clientHeight*ratio);"
            +"return w>0&&machine.offsetHeight>0&&Math.abs(machine.offsetWidth-w)<=2"
            +"&&Math.abs(machine.offsetHeight-w/ratio)<=2})()");
    }
    // The generated ROM mirrors KI1 and KI2 onto dots 6 and 5.
    // Adjacent dot 7 is their simultaneous neutral reference.
    private void waitKeys(int mask) throws Exception {
        String first=(mask&2)!=0?"d[7]-d[11]>10":"Math.abs(d[7]-d[11])<=5";
        String second=(mask&4)!=0?"d[3]-d[11]>10":"Math.abs(d[3]-d[11])<=5";
        waitJs("(()=>{const c=document.querySelector('.lcd');if(!c||c.width<8||!c.height)return false;const d=c.getContext('2d').getImageData(5,0,3,1).data;return d[11]>0&&("+first+")&&("+second+")})()");
    }
    private void waitLcd(boolean pressed) throws Exception {waitKeys(pressed?2:0);}
    private void key(String action) throws Exception {key(action,1);}
    private void key(String action,int digit) throws Exception {
        eval("window.dispatchEvent(new KeyboardEvent("+JSONObject.quote(action)+",{key:"+JSONObject.quote(Integer.toString(digit))+",code:"+JSONObject.quote("Digit"+digit)+",bubbles:true,cancelable:true}))");
    }
    private void independentKeys() throws Exception {
        waitKeys(0);
        key("keydown",1);waitKeys(2);
        key("keydown",2);waitKeys(6);
        key("keyup",1);waitKeys(4);
        key("keyup",2);waitKeys(0);
        // Observe every actual guest transition with normal short presses,
        // not an optimistic contact overlay or a configured CPS label.
        for(int i=0;i<6;i++){
            int digit=1+i%2;
            key("keydown",digit);waitKeys(digit==1?2:4);
            key("keyup",digit);waitKeys(0);
        }
    }
    private void back() throws Exception {
        instrument.sendKeyDownUpSync(KeyEvent.KEYCODE_BACK);
    }
    private void backFromDebugger() throws Exception {
        // Capture the state at dispatch too. A menu or dialog may already be
        // gone by the time the Java assertion reports its timeout.
        String before=eval("""
            (()=>{
                const state=()=>({
                    debug:!!document.querySelector('aside.debug'),
                    menu:!!document.querySelector('.device-shell .menu'),
                    zoom:!!document.querySelector('.zoom-controls'),
                    dialog:!!document.querySelector('dialog[open]'),
                    documentFocus:document.hasFocus(),active:document.activeElement?.tagName,
                    visualHeight:window.visualViewport?.height,layoutHeight:innerHeight
                });
                window.testBackEvents=0;
                window.testBackTrace=[];
                window.testBackListener=event=>{
                    if(++window.testBackEvents>4)return;
                    const entry=state();
                    window.testBackTrace.push(entry);
                    queueMicrotask(()=>{
                        entry.prevented=event.defaultPrevented;
                        entry.handler=event.backHandler??null;
                    });
                };
                window.addEventListener('emu-back',window.testBackListener,true);
                return state();
            })()
            """);
        android.util.Log.i("AndroidRuntimeSmoke","Before Back: "+before+" IME="+imeVisible()+" gameFocus="+gameFocused());
        try {
            back();
            waitJs("location.pathname==='/emu/'&&!document.querySelector('aside.debug')&&window.testBackEvents===1");
        } finally {
            android.util.Log.i("AndroidRuntimeSmoke","After Back: "+webState()+" IME="+imeVisible()+" gameFocus="+gameFocused());
            try {
                eval("window.removeEventListener('emu-back',window.testBackListener,true);"+
                    "delete window.testBackListener;delete window.testBackTrace;delete window.testBackEvents");
            } catch(Exception|AssertionError ignored){} // Navigation may have retired the document.
        }
    }
    private static byte[] readBytes(InputStream in) throws java.io.IOException {
        ByteArrayOutputStream out=new ByteArrayOutputStream();
        byte[] buffer=new byte[8192];
        for(int n;(n=in.read(buffer))!=-1;)out.write(buffer,0,n);
        return out.toByteArray();
    }
    private String shell(String cmd) throws Exception {
        try(InputStream in=new ParcelFileDescriptor.AutoCloseInputStream(instrument.getUiAutomation().executeShellCommand(cmd))){
            return new String(readBytes(in),StandardCharsets.UTF_8);
        }
    }
    private String gameComponent(){return target.getPackageName()+"/com.tele.u8emulator.Game";}
    private void foreground() throws Exception {
        String result=shell("am start -W -n "+gameComponent());
        assertTrue(result,result.contains("Status: ok"));
    }
    private boolean gameFocused() {
        AtomicReference<Boolean> state=new AtomicReference<>();
        instrument.runOnMainSync(()->state.set(activity.hasWindowFocus()));
        return Boolean.TRUE.equals(state.get());
    }
    private Boolean imeVisible() {
        AtomicReference<Boolean> state=new AtomicReference<>();
        instrument.runOnMainSync(()->{
            WindowInsetsCompat insets=ViewCompat.getRootWindowInsets(activity.getWindow().getDecorView());
            if(insets!=null)state.set(insets.isVisible(WindowInsetsCompat.Type.ime()));
        });
        return state.get();
    }
    private void waitImeHidden() throws Exception {
        // Android Back is first owned by a visible IME. JavaScript blur and
        // native insets transitions need not finish on the same frame.
        long deadline=SystemClock.elapsedRealtime()+8000;
        do {
            if(Boolean.FALSE.equals(imeVisible()))return;
            SystemClock.sleep(100);
        }while(SystemClock.elapsedRealtime()<deadline);
        fail("Expected IME hidden before navigation Back; "+focusState()+"; state="+webState());
    }
    private boolean focusWithin(boolean focused,long milliseconds) {
        long deadline=SystemClock.elapsedRealtime()+milliseconds;
        do {
            if(gameFocused()==focused)return true;
            SystemClock.sleep(100);
        }while(SystemClock.elapsedRealtime()<deadline);
        return false;
    }
    private String focusLines(String report,int limit,String... markers) {
        // UiAutomation.executeShellCommand calls Runtime.exec: shell pipes,
        // quotes and globbing are not interpreted. Filter diagnostic text here.
        StringBuilder selected=new StringBuilder();
        int count=0;
        for(String line:report.split("\\R")){
            for(String marker:markers)if(line.contains(marker)){
                if(count++>0)selected.append("; ");
                selected.append(line.trim());
                if(count>=limit)return selected.toString();
                break;
            }
        }
        return selected.toString();
    }
    private String currentWindow() throws Exception {
        return focusLines(shell("dumpsys window"),1,"mCurrentFocus=");
    }
    private String resumedActivities() throws Exception {
        return focusLines(shell("dumpsys activity activities"),4,"topResumedActivity","mResumedActivity");
    }
    private String activeUiPackage() {
        try{
            android.view.accessibility.AccessibilityNodeInfo root=instrument.getUiAutomation().getRootInActiveWindow();
            if(root==null)return "<none>";
            try{return String.valueOf(root.getPackageName());}
            finally{root.recycle();}
        }catch(Exception failure){return "<unavailable>";}
    }
    private String focusState() {
        try {
            return "Game focus="+gameFocused()+"; IME="+imeVisible()+"; window="+currentWindow()+"; accessibility="+activeUiPackage()
                +"; resumed="+resumedActivities();
        }catch(Exception failure){return "focus diagnostics unavailable: "+failure.getMessage();}
    }
    private void waitFocus(boolean focused) throws Exception {
        if(!focusWithin(focused,10000))fail("Expected Game focus="+focused+"; "+focusState());
    }
    private String documentPickerPackage(boolean save) throws Exception {
        // API 24 lacks the shell resolver flags. Package visibility filtering starts at 30.
        if(Build.VERSION.SDK_INT<30){
            ComponentName picker=new Intent(save?Intent.ACTION_CREATE_DOCUMENT:Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType(save?"text/plain":"*/*")
                .resolveActivity(target.getPackageManager());
            assertNotNull("No system document picker resolved",picker);
            assertNotEquals("Ambiguous system document picker","android",picker.getPackageName());
            return picker.getPackageName();
        }
        // Resolve the same action/MIME as Game, from the test shell (which
        // does not have the target app's package-visibility filtering).
        String resolved=shell("cmd package resolve-activity --brief --query-flags 65536 -a "
            +(save?Intent.ACTION_CREATE_DOCUMENT:Intent.ACTION_OPEN_DOCUMENT)
            +" -c "+Intent.CATEGORY_OPENABLE+" -t "+(save?"text/plain":"*/*"));
        for(String line:resolved.split("\\R")) {
            String component=line.trim();
            if(component.matches("[A-Za-z0-9_.]+/[A-Za-z0-9_.$]+")){
                String packageName=component.substring(0,component.indexOf('/'));
                if(!packageName.equals("android"))return packageName;
                throw new AssertionError("SAF intent resolved to an ambiguous system resolver: "+component);
            }
        }
        throw new AssertionError("No system document picker resolved: "+resolved);
    }
    private boolean pickerFocused(String packageName) throws Exception {
        if(gameFocused())return false;
        String window=currentWindow();
        if(!window.isEmpty())return window.contains(" "+packageName+"/");
        // Android diagnostic formatting may vary. Require agreement between
        // actual accessibility root and resumed app if the window line is absent.
        return activeUiPackage().equals(packageName)&&
            resumedActivities().contains(" "+packageName+"/");
    }
    private void cancelDocumentPicker(String packageName,String phase) throws Exception {
        waitFocus(false);
        // Losing the old window's focus does not mean the new DocumentsUI
        // has finished its transition, so a premature Back can miss it.
        long deadline=SystemClock.elapsedRealtime()+10000;
        while(!pickerFocused(packageName)&&SystemClock.elapsedRealtime()<deadline)
            SystemClock.sleep(150);
        assertTrue(phase+" did not open the resolved document picker; "+focusState(),pickerFocused(packageName));
        for(int attempt=1;attempt<=4;attempt++){
            // Back may hide the IME or navigate inside DocumentsUI. Send
            // another real Back only while that same picker still owns focus;
            // never force Game to the foreground or Back out of Game itself.
            android.util.Log.i("AndroidRuntimeSmoke",phase+" picker Back "+attempt+"; "+focusState());
            // Recheck immediately before injecting, after gathering diagnostics.
            if(!pickerFocused(packageName)){
                if(attempt>1&&focusWithin(true,2000))return;
                fail(phase+" left the picker before the expected Back/return; "+focusState());
            }
            shell("input keyevent 4");
            if(focusWithin(true,2000)){
                android.util.Log.i("AndroidRuntimeSmoke",phase+" returned to Game");
                return;
            }
        }
        fail(phase+" did not cancel after four picker Back actions; "+focusState());
    }
    private void saveFailureScreenshot() {
        try{
            android.graphics.Bitmap screenshot=instrument.getUiAutomation().takeScreenshot();
            if(screenshot!=null){
                try(FileOutputStream out=new FileOutputStream(new File(target.getFilesDir(),"android-ci-failure.png"))){
                    screenshot.compress(android.graphics.Bitmap.CompressFormat.PNG,100,out);
                }finally{screenshot.recycle();}
            }
        }catch(Exception|AssertionError diagnosticFailure){
            android.util.Log.w("AndroidRuntimeSmoke","Could not capture test failure screenshot",diagnosticFailure);
        }
    }
    private void openPackagePicker() throws Exception {
        // The enabled Import trigger opens an ActionMenu. Select its
        // package action as well, through the real Vue handlers, rather than
        // relying on a coordinate tap during Android inset/focus transitions.
        click("button.package-picker");
        click("button.package-picker[aria-expanded=true] + .model-menu > button:first-child");
    }
    private void safCancel() throws Exception {
        String createPicker=documentPickerPackage(true);
        String openPicker=documentPickerPackage(false);
        click("nav button:last-child");
        for(int i=0;i<2;i++){
            click(".settings [name=exportLogs]");
            cancelDocumentPicker(createPicker,"CREATE_DOCUMENT #"+(i+1));
            waitJs("document.querySelector('.settings [name=exportLogs]:not(:disabled)')");
            assertEquals("Cancelled export reported an error; "+webState(),"false",
                eval("Boolean(document.querySelector('.operation-toast [role=alert]'))"));
        }
        click("nav button:nth-child(2)");
        waitJs(card("fixture-browser")+"&&"+card("fixture-second"));
        String before=eval("document.querySelectorAll('article .folder').length");
        for(int i=0;i<2;i++){
            openPackagePicker();
            cancelDocumentPicker(openPicker,"OPEN_DOCUMENT #"+(i+1));
            waitJs("document.querySelector('button.package-picker[aria-expanded=false]:not(:disabled)')");
            assertEquals("Cancelled import displayed a password form","false",eval("Boolean(document.querySelector('.package-form'))"));
            assertEquals("Cancelled import changed model list",before,eval("document.querySelectorAll('article .folder').length"));
        }
    }
    private Instrumentation.ActivityMonitor fixturePicker(String action,String uri) throws Exception {
        IntentFilter filter=new IntentFilter(action);
        filter.addCategory(Intent.CATEGORY_OPENABLE);
        filter.addDataType("*/*");
        Intent data=new Intent().setData(Uri.parse(uri))
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION|Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        return instrument.addMonitor(filter,new Instrumentation.ActivityResult(Activity.RESULT_OK,data),true);
    }
    private void writeTextFixture(String uri,String text) throws Exception {
        try(java.io.OutputStream out=target.getContentResolver().openOutputStream(Uri.parse(uri),"wt")){
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
    }
    private void customTextReload() throws Exception {
        String uri="content://com.tele.u8emulator.test.fixture/file";
        String bar="#panel-rop .file-bar ";
        String list="document.querySelector('#panel-rop .rop-custom')?.textContent.trim()";
        click("#tab-rop");
        click("#panel-rop .rop-tabs button:last-child");
        writeTextFixture(uri,"first = { 0000 = \"00\" }");
        Instrumentation.ActivityMonitor picker=fixturePicker(Intent.ACTION_OPEN_DOCUMENT,uri);
        try{
            click(bar+"button:first-child");
            waitJs(list+"==='first'");
            // Remember is automatic. A provider without a persistent grant still supports live reads.
            waitJs("document.querySelector('#panel-rop [role=alert]')");
            assertEquals("false",eval("document.querySelector('"+bar+"label:last-of-type input').checked"));
            eval("window.__disabledChanges=0;window.__controls=new MutationObserver(r=>window.__disabledChanges+=r.length);"+
                "window.__controls.observe(document.querySelector('#panel-rop .rop-form'),{subtree:true,attributeFilter:['disabled']})");
            writeTextFixture(uri,"# name = {\n#   address = \"AA BB\"\n# }\n");
            waitJs("document.querySelector('#panel-rop [role=status]')");
            assertEquals("\"first\"",eval(list));
            writeTextFixture(uri,"unfinished = {");
            waitJs("document.querySelector('#panel-rop textarea').value==='unfinished = {'");
            assertEquals("\"first\"",eval(list));
            writeTextFixture(uri,"second = { 0000 = \"00\" }");
            waitJs(list+"==='second'");
            assertEquals("0",eval("window.__controls.disconnect();window.__disabledChanges"));
            click(bar+"label:first-of-type input");
            writeTextFixture(uri,"third = { 0000 = \"00\" }");
            SystemClock.sleep(1600);
            assertEquals("\"second\"",eval(list));
            click("#panel-rop .rop-form > button");
            waitJs(list+"==='third'");
            click(bar+"button:last-child");
            waitJs("!document.querySelector('#panel-rop textarea').readOnly");
            assertEquals(1,picker.getHits());
        }finally{instrument.removeMonitor(picker);}
    }
    private void submitPackagePassword(String password) throws Exception {
        waitJs("document.querySelector('.package-form input[type=password]:not(:disabled)')");
        eval("(()=>{const e=document.querySelector('.package-form input[type=password]');e.value="+JSONObject.quote(password)+";e.dispatchEvent(new Event('input',{bubbles:true}))})()");
        click(".package-form button.primary");
    }
    private void nativePackageRoundtrip() throws Exception {
        // Only generated fixtures. The actual Android chooser is intercepted
        // with a test provider result; production uses the same SAF URI/FD.
        final String uri="content://com.tele.u8emulator.test.fixture";
        final String password="fixture-only-🐱";
        eval(card("fixture-browser")+".querySelector('.model-options').click()");
        click(".model-menu button:nth-child(2)");
        waitJs("document.querySelector('dialog[aria-labelledby=export-title][open] input[type=password]')");
        eval("(()=>{const e=document.querySelector('dialog[aria-labelledby=export-title][open] input[type=password]');e.value="+JSONObject.quote(password)+";e.dispatchEvent(new Event('input',{bubbles:true}))})()");
        Instrumentation.ActivityMonitor save=fixturePicker(Intent.ACTION_CREATE_DOCUMENT,uri+"/file");
        try{
            click("dialog[aria-labelledby=export-title][open] button[type=submit]");
            waitJs("!document.querySelector('dialog[aria-labelledby=export-title][open]')");
            assertEquals(1,save.getHits());
        }finally{instrument.removeMonitor(save);}
        long bytes=0;
        try(InputStream stream=target.getContentResolver().openInputStream(Uri.parse(uri+"/file"))){
            assertNotNull(stream);byte[] block=new byte[8192];int read;
            while((read=stream.read(block))!=-1)bytes+=read;
        }
        assertTrue("Actual generated package must be nonempty",bytes>400000);
        File imported=new File(target.getExternalFilesDir(null),"models/native-roundtrip");
        assertFalse(imported.exists());
        Instrumentation.ActivityMonitor pick=fixturePicker(Intent.ACTION_OPEN_DOCUMENT,uri+"/pipe");
        try{
            openPackagePicker();
            waitJs("document.querySelector('.package-form input[type=password]:not(:disabled)')");
            assertEquals(1,pick.getHits());
            String prompt=eval("document.querySelector('.package-status').textContent");
            submitPackagePassword("wrong-fixture-password");
            waitJs("document.querySelector('.package-form input[type=password]:not(:disabled)')&&document.querySelector('.package-status')&&JSON.stringify(document.querySelector('.package-status').textContent)!=="+JSONObject.quote(prompt));
            assertFalse("Wrong password must not create a model",imported.exists());
            submitPackagePassword(password);
            waitJs("!document.querySelector('.package-form')&&"+card("native-roundtrip"));
            assertEquals("Retry must not reopen the picker",1,pick.getHits());
        }finally{instrument.removeMonitor(pick);}
        File original=new File(target.getExternalFilesDir(null),"models/fixture-browser");
        for(String name:new String[]{"test.bin","face.svg"}){
            try(InputStream expected=new FileInputStream(new File(original,name));
                InputStream actual=new FileInputStream(new File(imported,name))){
                assertArrayEquals(readBytes(expected),readBytes(actual));
            }
        }
    }
    @androidx.annotation.RequiresApi(29)
    private void rendererRecovery() throws Exception {
        AtomicReference<WebView> old=new AtomicReference<>();
        instrument.runOnMainSync(()->{
            old.set(findWeb(activity.getWindow().getDecorView()));
            WebViewRenderProcess process=old.get().getWebViewRenderProcess();
            assertNotNull(process);
            assertTrue(process.terminate()); // terminate only this synthetic test renderer
        });
        long deadline=SystemClock.elapsedRealtime()+15000;
        boolean replaced=false;
        while(SystemClock.elapsedRealtime()<deadline){
            AtomicReference<WebView> next=new AtomicReference<>();
            instrument.runOnMainSync(()->next.set(findWeb(activity.getWindow().getDecorView())));
            if(next.get()!=null&&next.get()!=old.get()){replaced=true;break;}
            SystemClock.sleep(100);
        }
        assertTrue("WebView renderer was not recreated",replaced);
        waitJs("location.pathname==='/emu/'&&document.querySelector('.lcd')&&!document.querySelector('.connection-message')");
    }

    private boolean portOpen(){
        try(Socket s=new Socket()){s.connect(new InetSocketAddress("127.0.0.1",8796),500);return true;}
        catch(Exception absent){return false;}
    }
    private void waitPort(boolean open) {
        long deadline=SystemClock.elapsedRealtime()+10000;
        while(SystemClock.elapsedRealtime()<deadline){if(portOpen()==open)return;SystemClock.sleep(100);}
        fail("MCP port should "+(open?"listen":"be closed")+"; state="+webState());
    }
    private void verifyOfflineLoopback() throws Exception {
        // Check loopback from the actual target process in airplane mode,
        // independently of the plugin/IPC, using an ephemeral port.
        try(ServerSocket listener=new ServerSocket();Socket client=new Socket()){
            listener.bind(new InetSocketAddress("127.0.0.1",0));
            listener.setSoTimeout(2000);
            client.connect(listener.getLocalSocketAddress(),2000);
            try(Socket accepted=listener.accept()){
                assertTrue(accepted.getInetAddress().isLoopbackAddress());
            }
        }
    }
    private void toggleMCP(boolean enabled) throws Exception {
        final String card="[data-plugin=MCP]";
        final String restart="dialog[open][aria-labelledby=plugin-restart-title]";
        waitJs("!document.querySelector('dialog[open]')");
        click(card+" .toggle."+(enabled?"primary":"stop"));
        // Configuration save, explicit restart, then native listener are
        // separate steps. Report the actual card/modal state at each failure.
        click(restart+" .primary");
        android.util.Log.i("AndroidRuntimeSmoke","MCP restart requested: "+enabled);
        waitJs("!document.querySelector("+JSONObject.quote(restart)+")");
        assertEquals("MCP restart reported a plugin error; state="+webState(),
            "false",eval("Boolean(document.querySelector('[data-plugin=MCP] [role=alert]'))"));
        waitJs("!document.querySelector('dialog[open]')");
        waitJs("document.querySelector('[data-plugin=MCP] .toggle."+(enabled?"stop":"primary")+"')"
            +"&&!document.querySelector('[data-plugin=MCP] .pending')");
        waitPort(enabled);
        android.util.Log.i("AndroidRuntimeSmoke","MCP listener verified: "+enabled);
    }
    private void mcp() throws Exception {
        assertFalse("Default Android host must not listen",portOpen());
        verifyOfflineLoopback();
        click("nav button:nth-last-child(2)");
        waitJs("document.querySelector('[data-plugin=ExamplePlugin] .toggle.stop')&&document.querySelector('[data-plugin=MCP] .toggle.primary')&&!document.querySelector('[data-plugin=PythonPlugin]')");
        toggleMCP(true);
        // Use raw loopback HTTP for the test rather than relaxing Android's
        // production cleartext policy to let HttpURLConnection access MCP.
        try(Socket rpc=new Socket()){
            rpc.connect(new InetSocketAddress("127.0.0.1",8796),3000);rpc.setSoTimeout(4000);
            byte[] body="{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}".getBytes(StandardCharsets.UTF_8);
            rpc.getOutputStream().write(("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:8796\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "+body.length+"\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
            rpc.getOutputStream().write(body);rpc.getOutputStream().flush();
            String response=new String(readBytes(rpc.getInputStream()),StandardCharsets.UTF_8);
            assertTrue(response.startsWith("HTTP/1.1 200")||response.startsWith("HTTP/1.0 200"));
            int offset=response.indexOf("\r\n\r\n");
            assertTrue(offset>=0);
            org.json.JSONArray tools=new JSONObject(response.substring(offset+4)).getJSONObject("result").getJSONArray("tools");
            assertTrue(tools.length()>0);
            for(int i=0;i<tools.length();i++)assertNotEquals("pause",tools.getJSONObject(i).getString("name"));
        }
        toggleMCP(false);
        click("nav button:nth-child(2)");
    }
    private void backAndStop(String name) throws Exception {
        waitFocus(true);
        waitImeHidden();
        instrument.waitForIdleSync();
        back();
        waitJs("location.pathname==='/'&&"+card(name)+"?.querySelector('.stop:not(:disabled)')");
        eval(card(name)+".querySelector('.stop').click()");
        waitJs(card(name)+"?.querySelector('.primary:not(:disabled)')");
        long deadline=SystemClock.elapsedRealtime()+10000;
        String worker="pidof "+target.getPackageName()+":emu_worker";
        while(!shell(worker).trim().isEmpty()&&SystemClock.elapsedRealtime()<deadline)SystemClock.sleep(50);
        assertTrue("Worker process must have exited before reopening",shell(worker).trim().isEmpty());
    }
    private int ramByte(File file){
        try(FileInputStream in=new FileInputStream(file)){return in.read();}
        catch(Exception missing){return -1;}
    }
    @Test public void installedPluginPlatformManifest() throws Exception {
        assertTrue(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":[\"android\",\"linux\"]}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"android\":true}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"android\":false}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":[\"linux\"],\"android\":true}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":[]}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":\"android\"}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":[\"android\",1]}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":[\"android\",\"Android\"]}")));
        assertFalse(PluginPackages.supportsAndroid(new JSONObject("{\"platforms\":[\"android\",\"android\\u0000\"]}")));
    }
    @Test public void shortcutStartsWithVisibleCalculator() throws Exception {
        fixture("fixture-browser");
        Intent shortcut=new Intent(target,Game.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            .putExtra("model_path","models/fixture-browser");
        activity=(Game)instrument.startActivitySync(shortcut);
        try {
            waitJs("location.pathname==='/emu/'&&document.querySelector('.lcd')");
            waitPanelSize();
            waitLcd(false);
            key("keydown");waitLcd(true);
            key("keyup");waitLcd(false);
        } finally {instrument.runOnMainSync(activity::finish);}
    }

    @Test public void runtimeTextUsesPackagedLocales() throws Exception {
        android.content.SharedPreferences prefs=target.getSharedPreferences("frontend",Context.MODE_PRIVATE);
        String saved=prefs.getString("locale",null);
        try {
            for(String file:target.getAssets().list("locales")) {
                if(!file.endsWith(".lc"))continue;
                RuntimeText.setLocale(target,file.substring(0,file.length()-3));
                for(String key:new String[]{"StartupUI.ShortcutCreated","Android.WebViewUpdate","Android.WebViewFailed","Web.Settings"}) {
                    try(java.io.BufferedReader reader=new java.io.BufferedReader(new java.io.InputStreamReader(
                            target.getAssets().open("locales/"+file),StandardCharsets.UTF_8))) {
                        String line;
                        while((line=reader.readLine())!=null && !line.startsWith(key+"=")){}
                        assertNotNull(file,line);
                        assertEquals(file,line.substring(key.length()+1),RuntimeText.get(target,key));
                    }
                }
            }
            String key="StartupUI.ModelUnavailable";
            RuntimeText.setLocale(target,"ja_JP");
            String ja=RuntimeText.get(target,key);
            RuntimeText.setLocale(target,"en_US");
            String en=RuntimeText.get(target,key);
            assertNotEquals(ja,en);
            RuntimeText.setLocale(target,"");
            android.content.res.Configuration config=new android.content.res.Configuration(target.getResources().getConfiguration());
            config.setLocale(java.util.Locale.JAPAN);
            Context japanese=target.createConfigurationContext(config);
            assertEquals(ja,RuntimeText.get(japanese,key));
            RuntimeText.setLocale(target,"en_US");
            assertEquals(en,RuntimeText.get(japanese,key));
        } finally {prefs.edit().putString("locale",saved).commit();}
    }

    // Start without an Activity so this test owns the native logger.
    @Test public void invalidWorkerLogsBeforeSessionCloses() throws Exception {
        File root=new File(target.getCacheDir(),"diagnostics-"+System.nanoTime());
        File logs=new File(root,"logs");
        File session=new File(logs,"session-0000000000000001-1-0");
        assertTrue(session.mkdirs());
        assertTrue(new File(logs,".sessions").createNewFile());
        assertTrue(new File(session,".active").createNewFile());
        try {
            byte[] path=Game.utf8(root.getAbsolutePath());
            assertEquals(1,Game.nativeRunWorker(-1,-1,path,path,path,Game.utf8("42"),
                Game.utf8(session.getAbsolutePath())));
            File log=new File(session,"worker-42-"+android.os.Process.myPid()+".log");
            StringBuilder contents=new StringBuilder();
            try(java.io.BufferedReader reader=new java.io.BufferedReader(new java.io.FileReader(log))) {
                for(String line;(line=reader.readLine())!=null;)contents.append(line).append('\n');
            }
            int error=contents.indexOf("Android worker failed");
            assertTrue(contents.toString(),error>=0 && error<contents.indexOf("Process shutting down"));
        } finally {
            for(File file:session.listFiles())file.delete();
            session.delete();
            for(File file:logs.listFiles())file.delete();
            logs.delete();
            root.delete();
        }
    }

    @Test public void nativeWebViewWorkerPluginsAndBackground() throws Exception {
        // Do not upload test traces/crashes to the project's real reporting
        // endpoint. The shipping application retains its existing reporting.
        try {Class.forName("io.sentry.Sentry").getMethod("close").invoke(null);}catch(Exception ignored){}
        fixture("fixture-browser");fixture("fixture-second");
        Intent intent=new Intent(target,Game.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        activity=(Game)instrument.startActivitySync(intent);
        try {
            waitJs("location.origin==='https://appassets.androidplatform.net'&&"+card("fixture-browser"));
            waitJs("document.querySelector('.license-link')"); // startup metadata/notice is asynchronous
            // This synthetic smoke exercises emulator functionality, not the
            // upstream updater. Disable its existing preference in this fresh
            // WebView and notify the mounted Vue preference (same-document
            // localStorage writes do not emit their own storage event). An
            // already in-flight release response must not open a late modal.
            assertEquals("true",eval("(()=>{const key='casioemu.checkUpdates';localStorage.setItem(key,'false');window.dispatchEvent(new StorageEvent('storage',{key,newValue:'false'}));return localStorage.getItem(key)==='false'})()"));
            // Only dismiss the startup notice, using its own controls.
            // Do not silently close a plugin/settings dialog or a later error.
            eval("(()=>{const notice=document.querySelector('.startup-dialog[open]');if(!notice)return;const hide=notice.querySelector('.skip input');if(hide&&!hide.checked)hide.click();notice.querySelector('button[autofocus]')?.click()})()");
            waitJs("!document.querySelector('dialog[open]')");
            mcp();safCancel();nativePackageRoundtrip();
            // A warm legacy auth intent with no pending login is harmless and
            // must not initiate a provider request.
            String callback=shell("am start -W -n "+gameComponent()+" -a android.intent.action.VIEW -d u8emu://online-auth?approval_grant=fixture");
            assertTrue(callback,callback.contains("Status: ok"));
            waitJs("location.pathname==='/'&&"+card("fixture-browser"));
            launch("fixture-browser");
            instrument.runOnMainSync(()->activity.setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE));
            waitJs("innerWidth>innerHeight&&document.querySelector('.lcd')&&!document.querySelector('.connection-message')");
            waitPanelSize();
            instrument.runOnMainSync(()->activity.setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_PORTRAIT));
            waitJs("innerHeight>innerWidth&&document.querySelector('.lcd')&&!document.querySelector('.connection-message')");
            waitPanelSize();
            if(Build.VERSION.SDK_INT>=29)rendererRecovery();
            independentKeys();
            // The plugin's actual DivKit UI is backed by its loaded native .so.
            openDebugger();click("#tab-plugin-ExamplePlugin");
            waitJs("document.querySelector('#panel-plugin-ExamplePlugin select')&&!document.querySelector('#panel-plugin-ExamplePlugin [role=alert]')");
            customTextReload();
            click("#tab-Ram");
            waitJs("document.querySelector('#panel-Ram button.hex-cell:enabled')");
            eval("window.testAddress=document.querySelector('#panel-Ram button.hex-cell:enabled').dataset.addr");
            click("#panel-Ram button.hex-cell:enabled");
            waitJs("document.activeElement.matches('#panel-Ram input.hex-cell')&&document.activeElement.dataset.addr===window.testAddress");
            assertEquals("1",eval("document.querySelectorAll('#panel-Ram input.hex-cell').length"));
            eval("document.activeElement.blur();delete window.testAddress");
            waitImeHidden();
            click("#tab-code");
            waitJs("document.querySelector('#panel-code .op-line')");
            click(".debug-bar .close-panel");
            waitJs("!document.querySelector('aside.debug')");
            openDebugger();click("#tab-code");
            waitJs("document.querySelector('#panel-code .op-line')");
            click("#tab-watch");
            waitJs("document.querySelector('#tab-watch[aria-selected=true]')&&document.querySelector('#panel-watch')?.getBoundingClientRect().width>0");
            click("#panel-watch .cpu-controls button:first-child");
            waitJs("document.querySelector('#panel-watch .cpu-controls button:nth-child(2):not(:disabled)')");
            instrument.runOnMainSync(()->assertTrue(activity.moveTaskToBack(true)));
            waitFocus(false);
            foreground();waitFocus(true);
            waitJs("document.querySelector('#tab-watch[aria-selected=true]')&&document.querySelector('#panel-watch .cpu-controls button:nth-child(2):not(:disabled)')");
            click("#panel-watch .cpu-controls button:first-child");
            waitJs("document.querySelector('#panel-watch .cpu-controls button:nth-child(2):disabled')");
            waitFocus(true);waitImeHidden();
            backFromDebugger();
            File saved=new File(target.getExternalFilesDir(null),"models/fixture-browser/ram.dmp");
            key("keydown");waitLcd(true);
            long previousSave=saved.lastModified();
            instrument.runOnMainSync(()->assertTrue(activity.moveTaskToBack(true)));
            long deadline=SystemClock.elapsedRealtime()+5000;
            while((ramByte(saved)!=2||saved.lastModified()<=previousSave)&&SystemClock.elapsedRealtime()<deadline)SystemClock.sleep(50);
            assertEquals("RAM must persist promptly when backgrounded",2,ramByte(saved));
            assertTrue("Background must perform a new immediate save",saved.lastModified()>previousSave);
            foreground();
            waitLcd(false);
            key("keydown");waitLcd(true);
            key("keyup");waitLcd(false);
            backAndStop("fixture-browser");
            // Existing Android launcher shortcuts explicitly address Game and
            // deliver model_path, without a new component or ABI.
            String shortcut=shell("am start -W -n "+gameComponent()+" --es model_path models/fixture-second");
            assertTrue(shortcut,shortcut.contains("Status: ok"));
            waitJs("location.pathname==='/emu/'&&document.querySelector('.lcd')&&!document.querySelector('.connection-message')");
            backAndStop("fixture-second");
            launch("fixture-browser");backAndStop("fixture-browser");
            assertFalse("No default listener after worker restart",portOpen());
        } catch(Exception|AssertionError failure) {
            // Capture the actual synthetic AVD window before finishing Game.
            saveFailureScreenshot();
            throw failure;
        } finally {instrument.runOnMainSync(activity::finish);}
    }
}
