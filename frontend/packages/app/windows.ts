// A WebView2 host can handle window.open by focusing an existing native window.
// In this case there is no new WindowProxy to return to the calling page.
export function usesNativeWindows() {
  return Boolean((window as Window & {chrome?:{webview?:unknown}}).chrome?.webview)
}

type Rect = { left:number, top:number, width:number, height:number }
const clamp = (n:number, lo:number, hi:number) => Math.max(lo, Math.min(hi,n))

export function popupRect(host:Rect, screen:Rect) {
  const gap = 10
  // Leave room for the popup's frame and browser toolbar outside its content.
  const frame = 16, toolbar = 90
  const right = screen.left + screen.width, bottom = screen.top + screen.height
  const x = host.left + host.width + gap, y = host.top + host.height + gap
  const after = right - x, before = host.left - gap - screen.left
  const below = bottom - y, above = host.top - gap - screen.top
  const w = Math.min(1100,screen.width-frame)
  const h = Math.min(850,screen.height-toolbar)
  const onRight = after >= w+frame || after >= before
  const room = onRight ? after : before
  const vertical = room < 300+frame && Math.max(above,below) >= 300+toolbar
  const width = vertical ? w : Math.min(w,Math.max(300,room-frame))
  const height = vertical ? Math.min(h,Math.max(above,below)-toolbar) : h
  const left = vertical ? host.left : onRight ? x : host.left-gap-width-frame
  const top = !vertical ? host.top : below >= above ? y : host.top-gap-height-toolbar
  return {width,height,left:clamp(left,screen.left,right-width-frame),top:clamp(top,screen.top,bottom-height-toolbar)}
}

export function fitPanel(rect:Rect, width:number, height:number, folded:boolean) {
  const w = clamp(rect.width,Math.min(260,width),width)
  const h = clamp(rect.height,Math.min(210,height),height)
  return { width:w, height:h, left:clamp(rect.left,0,width-w),
    top:clamp(rect.top,0,height-(folded ? 40 : h)) }
}

export function emulatorPopupFeatures(model:{width:number,height:number},screen:{availWidth:number,availHeight:number,availLeft?:number,availTop?:number}) {
  const ratio=model.width/model.height
  const height=Math.max(100,Math.min(890,screen.availHeight-100,Math.floor(screen.availWidth/ratio)))
  return 'popup,width='+Math.round(height*ratio)+',height='+height+
    ',left='+(screen.availLeft??0)+',top='+(screen.availTop??0)
}
