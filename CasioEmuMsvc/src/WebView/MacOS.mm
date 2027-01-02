#include "Platform/Log.hpp"
#include "../Server/Arguments.hpp"
#include "Bridge.hpp"
#include "WebKitHost.hpp"
#include "WindowManager.hpp"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <utility>
#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>

using namespace casioemu::desktop;
namespace fs=std::filesystem;
namespace {
NSString* text(std::string_view s) {
    return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding];
}
std::string utf8(NSString* s) { return s.UTF8String ?: ""; }
bool appPage(NSURL* url) { return webkit::application(utf8(url.absoluteString)); }
bool external(NSURL* url) {
    return ([url.scheme isEqual:@"https"] || [url.scheme isEqual:@"http"]) && [NSWorkspace.sharedWorkspace openURL:url];
}
void onUi(Task fn) {
    dispatch_async(dispatch_get_main_queue(),^{ fn(); });
}
void event(WKWebView* view,NSString* name,const std::string& json) {
    NSString* script=[NSString stringWithFormat:@"window.dispatchEvent(new CustomEvent('%@',{detail:JSON.parse(%@)}))",
        name,text(Json(json).dump(-1,' ',true))];
    [view evaluateJavaScript:script completionHandler:nil];
}
void chooseNativeFile(NSWindow* window,PickerMode mode,const std::string& name,NativeFileChosen chosen) {
    const bool save=mode==PickerMode::Save;
    const bool folder=mode==PickerMode::ModelFolder;
    if(!window){chosen({});return;}
    NSSavePanel* panel=save?[NSSavePanel savePanel]:[NSOpenPanel openPanel];
    if(!panel){chosen({{},true});return;}
    if(!folder && mode!=PickerMode::Text)panel.allowedFileTypes=save&&name.ends_with(".txt")?@[@"txt"]:@[@"package"];
    if(save)panel.nameFieldStringValue=text(name);
    else {
        NSOpenPanel* open=(NSOpenPanel*)panel;
        open.canChooseFiles=!folder;
        open.canChooseDirectories=folder;
        open.allowsMultipleSelection=NO;
    }
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response){
        NativeFileChoice result;
        if(response==NSModalResponseOK){
            NSURL* url=panel.URL;
            try {
                const char* selected=url.fileSystemRepresentation;
                if(url.isFileURL&&selected)result.file=selectedPath(fs::path(selected),mode);
                else result.failed=true;
            }catch(...){result.failed=true;}
        }
        try{chosen(std::move(result));}catch(...){}
    }];
}
struct MacWindow : WindowState {
    NSWindow* window=nil;
    WKWebView* view=nil;
    void* parent=nullptr;
    std::shared_ptr<Bridge> bridge;
    bool checking=false;
    CloseReason reason=CloseReason::Failure;
};
using MacWindowPtr=std::shared_ptr<MacWindow>;
void* key(NSWindow* window) { return (__bridge void*)window; }

NSRect frameFor(const WindowTarget& target,NSWindow* parent,WKWindowFeatures* features,
                const casioemu::server::Selection& selected,NSWindowStyleMask style) {
    NSScreen* screen=parent.screen ?: NSScreen.mainScreen;
    NSRect work=screen.visibleFrame;
    CGFloat width=features.width ? features.width.doubleValue : 1180;
    CGFloat height=features.height ? features.height.doubleValue : 820;
    CGFloat bar=[NSWindow frameRectForContentRect:NSMakeRect(0,0,100,100) styleMask:style].size.height-100;
    NSRect r=NSMakeRect(0,0,MIN(work.size.width,MAX(100,width)),MIN(work.size.height,MAX(100,height+bar)));
    r.origin=NSMakePoint(NSMidX(work)-r.size.width/2,NSMidY(work)-r.size.height/2);
    if (target.kind==WindowKind::Emulator) {
        if (!features.width && selected.width>0 && selected.height>0) {
            width=selected.width;
            height=selected.height;
        }
        r=work;
        r.size.width=MIN(work.size.width,MAX(100,std::round((work.size.height-bar)*width/MAX(1,height))));
    } else if (target.kind==WindowKind::Debugger && parent) {
        NSRect host=parent.frame;
        CGFloat right=NSMaxX(work)-NSMaxX(host)-8, left=NSMinX(host)-NSMinX(work)-8;
        r.size.height=work.size.height;
        r.origin.y=NSMinY(work);
        r.size.width=MIN(work.size.width,MAX(320,MAX(left,right)));
        r.origin.x=right>=left ? NSMaxX(work)-r.size.width : NSMinX(work);
    }
    return r;
}
void addEditCommands(NSMenu* edit) {
    [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [edit addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
}
void menus() {
    NSMenu* bar=[NSMenu new];
    NSMenu* app=[[NSMenu alloc] initWithTitle:@"CasioEmu"];
    [app addItemWithTitle:@"Quit CasioEmu" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu* edit=[[NSMenu alloc] initWithTitle:@"Edit"];
    addEditCommands(edit);
    NSMenu* window=[[NSMenu alloc] initWithTitle:@"Window"];
    [window addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [window addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    for (NSMenu* menu in @[app,edit,window]) {
        NSMenuItem* item=[NSMenuItem new];
        item.submenu=menu;
        [bar addItem:item];
    }
    NSApp.mainMenu=bar;
    NSApp.windowsMenu=window;
}
}

@interface CEWebView : WKWebView
@end
@implementation CEWebView
- (void)willOpenMenu:(NSMenu*)menu withEvent:(NSEvent*)event {
    [super willOpenMenu:menu withEvent:event];
    // AppKit supplies the proposed menu rather than an editable hit-test flag.
    BOOL editable=NO;
    for (NSMenuItem* item in menu.itemArray)
        if (item.action==@selector(paste:) || [item.identifier hasSuffix:@"Paste"]) { editable=YES; break; }
    [menu removeAllItems];
    if (editable) addEditCommands(menu);
}
@end

@interface CEWebHost : NSObject <NSApplicationDelegate,NSWindowDelegate,WKUIDelegate,WKNavigationDelegate,
    WKURLSchemeHandler,WKScriptMessageHandler,WKDownloadDelegate> {
@public
    std::unique_ptr<Backend> backend;
    casioemu::server::Selection selected;
    WindowManager<void*,MacWindow> manager;
    NSHashTable* requests;
    NSMapTable* destinations;
    BOOL quitting,confirmingQuit;
    unsigned closingDepth;
}
- (WKWebView*)open:(WindowTarget)target parent:(NSWindow*)parent configuration:(WKWebViewConfiguration*)config features:(WKWindowFeatures*)features;
- (void)stopLoop;
@end

@implementation CEWebHost
- (MacWindowPtr)find:(NSWindow*)window {
    auto it=manager.windows.find(key(window));
    return it==manager.windows.end() ? MacWindowPtr{} : it->second;
}
- (void)show:(NSWindow*)window {
    if (window.miniaturized) [window deminiaturize:nil];
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
- (void)attach:(const MacWindowPtr&)w {
    if (w->bridge) w->bridge->close();
    w->bridge=std::make_shared<Bridge>(*backend,onUi,[weak=std::weak_ptr(w)](std::string data){
        if (auto win=weak.lock()) event(win->view,@"casio-native",data);
    },[](const std::string& url){return external([NSURL URLWithString:text(url)]);},
       Bridge::Share{},[weak=std::weak_ptr(w)](PickerMode mode,std::string name,NativeFileChosen chosen){
        auto active=weak.lock();
        if(!active){chosen({});return;}
        chooseNativeFile(active->window,mode,name,std::move(chosen));
    });
}
- (WKWebView*)open:(WindowTarget)target parent:(NSWindow*)parent configuration:(WKWebViewConfiguration*)config features:(WKWindowFeatures*)features {
    if (auto existing=manager.findTarget(target)) {
        [self show:existing->window];
        return nil;
    }
    if (!config) {
        config=[WKWebViewConfiguration new];
        [config setURLSchemeHandler:self forURLScheme:@"casioemu"];
        WKContentWorld* world=[WKContentWorld worldWithName:text(webkit::world)];
        [config.userContentController addScriptMessageHandler:self contentWorld:world name:@"casio"];
        WKUserScript* script=[[WKUserScript alloc] initWithSource:text(webkit::relay)
            injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES inContentWorld:world];
        [config.userContentController addUserScript:script];
        config.preferences.javaScriptCanOpenWindowsAutomatically=YES;
    }
    auto w=std::make_shared<MacWindow>();
    w->target=target;
    w->parent=target.followsOpener()?key(parent):nullptr;
    NSWindowStyleMask style=NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable;
    NSRect frame=frameFor(target,parent,features,selected,style);
    if (target.kind==WindowKind::Emulator) {
        NSRect work=(parent.screen ?: NSScreen.mainScreen).visibleFrame;
        for (size_t i=0;i<manager.windows.size();++i) {
            CGFloat next=NSMinX(frame);
            for (const auto& [_,other]:manager.windows)
                if (other->target.kind==WindowKind::Emulator && !other->window.miniaturized &&
                    NSIntersectsRect(frame,other->window.frame))
                    next=MAX(next,NSMaxX(other->window.frame)+8);
            if (next==NSMinX(frame) || next+frame.size.width>NSMaxX(work)) break;
            frame.origin.x=next;
        }
    }
    NSRect content=[NSWindow contentRectForFrameRect:frame styleMask:style];
    NSWindow* window=[[NSWindow alloc] initWithContentRect:content styleMask:style backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed=NO;
    window.title=@"CasioEmu";
    w->window=window;
    manager.windows.emplace(key(window),w);
    window.delegate=self;
    WKWebView* view=[[CEWebView alloc] initWithFrame:window.contentView.bounds configuration:config];
    if (@available(macOS 13.3,*)) view.inspectable=enableWebInspector;
    view.allowsMagnification=NO;
    w->view=view;
    view.UIDelegate=self;
    view.navigationDelegate=self;
    view.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    window.contentView=view;
    [view addObserver:self forKeyPath:@"title" options:NSKeyValueObservingOptionNew context:nullptr];
    [self attach:w];
    [self show:window];
    if (!parent) {
        NSString* path=target.kind==WindowKind::Emulator ? text("/emu/#?id="+target.instance) : @"/";
        [view loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:[@"casioemu://app" stringByAppendingString:path]]]];
    }
    return view;
}
- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    requests=[NSHashTable hashTableWithOptions:NSPointerFunctionsObjectPointerPersonality];
    destinations=[NSMapTable weakToStrongObjectsMapTable];
    WindowTarget target{selected.id.empty()?WindowKind::Launcher:WindowKind::Emulator,selected.id};
    [self open:target parent:nil configuration:nil features:nil];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication*)sender hasVisibleWindows:(BOOL)visible {
    [self open:WindowTarget{WindowKind::Launcher} parent:nil configuration:nil features:nil];
    return NO;
}
- (void)closeWindow:(const MacWindowPtr&)w {
    if (!quitting && w->quitsOnRequestedClose()) {
        backend->cancelAuthorization();
        [self stopLoop]; // Existing shutdown closes every view and stops all workers.
    } else {
        w->reason=CloseReason::Requested;
        [w->window close];
    }
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    auto w=[self find:sender];
    if (!w) return YES;
    if (w->checking) return NO;
    if ((w->target.kind!=WindowKind::Launcher && w->target.kind!=WindowKind::Emulator) || !appPage(w->view.URL)) {
        [self closeWindow:w];
        return NO;
    }
    w->checking=true;
    [w->view evaluateJavaScript:@"window.dispatchEvent(new Event('emu-before-close',{cancelable:true}))"
        completionHandler:^(id result,NSError* error){
            w->checking=false;
            if ((!result || [result boolValue]) && [self find:sender]) [self closeWindow:w];
        }];
    return NO;
}
- (void)stopLoop {
    [NSApp stop:nil];
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:YES];
}
- (void)windowWillClose:(NSNotification*)notification {
    NSWindow* window=notification.object;
    auto w=[self find:window];
    if (!w) return;
    ++closingDepth;
    manager.windows.erase(key(window));
    [w->view removeObserver:self forKeyPath:@"title"];
    w->bridge->close();
    w->view.navigationDelegate=nil;
    w->view.UIDelegate=nil;
    for (auto child:manager.childrenOf(key(window))) [child->window close];
    if (w->target.kind==WindowKind::Launcher) backend->cancelAuthorization();
    const auto action=manager.afterClose(*w,quitting?CloseReason::Shutdown:w->reason);
    if (action==CloseAction::StopInstance) backend->stop(w->target.instance);
    else if (action==CloseAction::ShowLauncher) {
        auto launcher=manager.findTarget({WindowKind::Launcher});
        if (!launcher) [self open:WindowTarget{WindowKind::Launcher} parent:nil configuration:nil features:nil];
        else if (!launcher->window.visible && !launcher->window.miniaturized) [self show:launcher->window];
    }
    auto home=manager.findTarget({WindowKind::Launcher});
    if (--closingDepth==0 && !quitting && (manager.windows.empty() ||
        (manager.windows.size()==1 && home && !home->window.visible && !home->window.miniaturized)))
        [self stopLoop];
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    auto home=manager.findTarget({WindowKind::Launcher});
    if (!home || !appPage(home->view.URL)) [self stopLoop];
    else if (!confirmingQuit) {
        confirmingQuit=YES;
        [self show:home->window];
        [home->view evaluateJavaScript:@"window.dispatchEvent(new Event('emu-before-quit',{cancelable:true}))"
            completionHandler:^(id result,NSError* error){
                self->confirmingQuit=NO;
                if (!result || [result boolValue]) [self stopLoop];
            }];
    }
    return NSTerminateCancel;
}
- (void)shutdown {
    quitting=YES;
    while (!manager.windows.empty()) [manager.windows.begin()->second->window close];
    backend.reset();
}

- (void)webView:(WKWebView*)view startURLSchemeTask:(id<WKURLSchemeTask>)task {
    auto w=[self find:view.window];
    auto uri=utf8(task.request.URL.absoluteString);
    if (!w || !webkit::local(uri) || ![task.request.HTTPMethod isEqual:@"GET"]) {
        [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorUnsupportedURL userInfo:nil]];
        return;
    }
    auto path=uri.substr(webkit::origin.size());
    if (auto hash=path.find('#');hash!=path.npos) path.resize(hash);
    [requests addObject:task];
    auto finish=[self,task](casioemu::net::Response res) {
        if (![self->requests containsObject:task]) return;
        NSMutableDictionary* headers=[NSMutableDictionary dictionary];
        for (const auto& [k,v]:res.headers) headers[text(k)]=text(v);
        headers[@"Access-Control-Allow-Origin"]=@"*";
        NSHTTPURLResponse* response=[[NSHTTPURLResponse alloc] initWithURL:task.request.URL
            statusCode:res.status HTTPVersion:@"HTTP/1.1" headerFields:headers];
        [task didReceiveResponse:response];
        if (![self->requests containsObject:task]) return;
        if (!res.body.empty()) [task didReceiveData:[NSData dataWithBytes:res.body.data() length:res.body.size()]];
        if (![self->requests containsObject:task]) return;
        [self->requests removeObject:task];
        [task didFinish];
    };
    if (path.starts_with(webkit::packetPrefix))
        finish(webkit::packetResponse(appPage(view.URL)?w->bridge.get():nullptr,
            std::string_view(path).substr(webkit::packetPrefix.size())));
    else w->bridge->resource(std::move(path),std::move(finish));
}
- (void)webView:(WKWebView*)view stopURLSchemeTask:(id<WKURLSchemeTask>)task {
    [requests removeObject:task];
}
- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message {
    if (!message.frameInfo.mainFrame || ![message.body isKindOfClass:NSString.class]) return;
    auto w=[self find:message.webView.window];
    if (!w) return;
    NSURL* source=message.frameInfo.request.URL;
    auto cmd=utf8(message.body);
    if (cmd=="emu-activate" && (appPage(source) ||
        (w->target.kind==WindowKind::Child && [source.absoluteString isEqual:@"about:blank"]))) [self show:w->window];
    else if (cmd=="emu-close" && appPage(source) &&
             (w->target.kind==WindowKind::Emulator || w->target.kind==WindowKind::Launcher))
        [self closeWindow:w];
    else if (cmd=="emu-quit" && appPage(source) && w->target.kind==WindowKind::Launcher)
        [self stopLoop];
    else if (appPage(source)) {
        if (webkit::pasteText(*w->bridge,cmd,[&](webkit::PasteReply reply) {
            NSString* value=[w->window isKeyWindow] ?
                [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString] : nil;
            reply(value.UTF8String);
        })) return;
        webkit::dispatchMessage(*w,*w->bridge,cmd,[self](const std::string& report) {
            if (auto home=self->manager.findTarget({WindowKind::Launcher})) event(home->view,@"casio-launch-result",report);
        });
    }
}
- (WKWebView*)webView:(WKWebView*)view createWebViewWithConfiguration:(WKWebViewConfiguration*)config
    forNavigationAction:(WKNavigationAction*)action windowFeatures:(WKWindowFeatures*)features {
    NSURL* url=action.request.URL;
    auto uri=utf8(url.absoluteString);
    if (!appPage(url) && !uri.empty() && uri!="about:blank") {
        if (action.navigationType==WKNavigationTypeLinkActivated) external(url);
        return nil;
    }
    WindowTarget target{WindowKind::Child};
    if (webkit::local(uri)) {
        auto path=uri.substr(webkit::origin.size());
        target=WindowTarget::local(std::wstring(path.begin(),path.end()));
    }
    return [self open:target parent:view.window configuration:config features:features];
}
- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSURL* url=action.request.URL;
    if (appPage(url) || [url.absoluteString isEqual:@"about:blank"]) {
        decide(WKNavigationActionPolicyAllow);
    } else if ([url.scheme isEqual:@"blob"]) {
        decide(WKNavigationActionPolicyDownload);
    } else {
        decide(WKNavigationActionPolicyCancel);
        if (action.navigationType==WKNavigationTypeLinkActivated) external(url);
    }
}
- (void)webView:(WKWebView*)view didStartProvisionalNavigation:(WKNavigation*)navigation {
    if (auto w=[self find:view.window]) [self attach:w];
}
- (void)observeValueForKeyPath:(NSString*)path ofObject:(id)object change:(NSDictionary*)change context:(void*)context {
    WKWebView* view=object;
    if (view.title.length) view.window.title=view.title;
}
- (void)webViewDidClose:(WKWebView*)view { [view.window performClose:nil]; }
- (void)webView:(WKWebView*)view didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    if (error.code!=NSURLErrorCancelled)
        casioemu::logger::Warn("WebView","WKWebView provisional navigation failed (code %ld)",long(error.code));
}
- (void)webView:(WKWebView*)view didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    if (error.code!=NSURLErrorCancelled)
        casioemu::logger::Warn("WebView","WKWebView navigation failed (code %ld)",long(error.code));
}
- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view {
    casioemu::logger::Error("WebView","WKWebView content process terminated");
    auto w=[self find:view.window];
    if (!w) return;
    if (w->retryRenderer()) [view reload];
    else [view.window close];
}
- (void)webView:(WKWebView*)view runOpenPanelWithParameters:(WKOpenPanelParameters*)params
    initiatedByFrame:(WKFrameInfo*)frame completionHandler:(void (^)(NSArray<NSURL*>*))done {
    NSOpenPanel* panel=[NSOpenPanel openPanel];
    panel.allowsMultipleSelection=params.allowsMultipleSelection;
    panel.canChooseDirectories=params.allowsDirectories;
    [panel beginSheetModalForWindow:view.window completionHandler:^(NSModalResponse response){
        done(response==NSModalResponseOK ? panel.URLs : nil);
    }];
}
- (void)webView:(WKWebView*)view runJavaScriptConfirmPanelWithMessage:(NSString*)message
    initiatedByFrame:(WKFrameInfo*)frame completionHandler:(void (^)(BOOL))done {
    NSAlert* alert=[NSAlert new];
    alert.messageText=message;
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert beginSheetModalForWindow:view.window completionHandler:^(NSModalResponse result){done(result==NSAlertFirstButtonReturn);}];
}
- (void)webView:(WKWebView*)view runJavaScriptAlertPanelWithMessage:(NSString*)message
    initiatedByFrame:(WKFrameInfo*)frame completionHandler:(void (^)(void))done {
    NSAlert* alert=[NSAlert new];
    alert.messageText=message;
    [alert beginSheetModalForWindow:view.window completionHandler:^(NSModalResponse result){done();}];
}
- (void)webView:(WKWebView*)view navigationAction:(WKNavigationAction*)action didBecomeDownload:(WKDownload*)download {
    download.delegate=self;
}
- (void)download:(WKDownload*)download decideDestinationUsingResponse:(NSURLResponse*)response
    suggestedFilename:(NSString*)name completionHandler:(void (^)(NSURL*))done {
    NSSavePanel* panel=[NSSavePanel savePanel];
    panel.nameFieldStringValue=name.lastPathComponent;
    [panel beginWithCompletionHandler:^(NSModalResponse result){
        if (result!=NSModalResponseOK) {done(nil);return;}
        // WKDownload requires a nonexistent destination. Replace an approved
        // existing file only once the download has completed successfully.
        NSURL* temp=[panel.URL.URLByDeletingLastPathComponent URLByAppendingPathComponent:NSUUID.UUID.UUIDString];
        [self->destinations setObject:@[temp,panel.URL] forKey:download];
        done(temp);
    }];
}
- (void)downloadDidFinish:(WKDownload*)download {
    NSArray<NSURL*>* pair=[destinations objectForKey:download];
    if (!pair) return;
    NSError* error=nil;
    NSFileManager* files=NSFileManager.defaultManager;
    if ([files fileExistsAtPath:pair[1].path])
        [files replaceItemAtURL:pair[1] withItemAtURL:pair[0] backupItemName:nil options:0 resultingItemURL:nullptr error:&error];
    else [files moveItemAtURL:pair[0] toURL:pair[1] error:&error];
    [destinations removeObjectForKey:download];
    if (error) [NSApp presentError:error];
}
- (void)download:(WKDownload*)download didFailWithError:(NSError*)error resumeData:(NSData*)data {
    NSArray<NSURL*>* pair=[destinations objectForKey:download];
    if (pair) [NSFileManager.defaultManager removeItemAtURL:pair.firstObject error:nullptr];
    [destinations removeObjectForKey:download];
    if (error.code!=NSURLErrorCancelled) [NSApp presentError:error];
}
@end

int RunMacWebView(std::map<std::string,std::string> args,const char* executable) try {
    @autoreleasepool {
        if (@available(macOS 11.3,*)) {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
            menus();
            // Match ImGui's working directory, including relative model paths.
            auto exe=fs::absolute(executable);
            fs::current_path(exe.parent_path());
            if (!args.contains("models")) fs::create_directory("models");
            CEWebHost* host=[CEWebHost new];
            host->backend=std::make_unique<Backend>(args,exe.c_str());
            host->selected=host->backend->selected();
            NSApp.delegate=host;
            [NSApp run];
            [host shutdown];
            NSApp.delegate=nil;
            return 0;
        }
        casioemu::logger::Error("WebView","WebView requires macOS 11.3 or later.");
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp activateIgnoringOtherApps:YES];
        NSAlert* alert=[NSAlert new];
        alert.alertStyle=NSAlertStyleWarning;
        alert.messageText=@"CasioEmu requires macOS 11.3 or later for the WebView interface.";
        alert.informativeText=@"Update macOS and try again.";
        [alert addButtonWithTitle:@"OK"];
        [alert runModal];
        return 1;
    }
} catch (const std::exception& e) {
    casioemu::logger::Error("WebView","Cannot start macOS WebView");
    std::fprintf(stderr,"Cannot start macOS WebView: %s\n",e.what());
    return 1;
}
