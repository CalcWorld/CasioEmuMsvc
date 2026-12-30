import { localBackend } from '../sdk/transport.ts'

// Keep the reason on this event only, so a WebView test can inspect it after dispatch.
export function consumeBack(event:Event & {backHandler?:string},handler:string) {
  event.backHandler=handler
  event.preventDefault()
}

// A single Android document keeps the launcher, its scroll position and decoded images alive.
export function navigateMobile(url:string) {
  history.replaceState(null,'',url)
  window.dispatchEvent(new Event('emu-route'))
}

// UI parameters stay out of HTTP cache keys. Accept previous bookmarked URLs.
export function pageParams(url:Pick<Location,'hash'|'search'>=location) {
  return new URLSearchParams(url.hash.startsWith('#?')?url.hash.slice(2):url.search)
}
export function pageUrl(path:string,params:URLSearchParams|Record<string,string>) {
  const query=new URLSearchParams(params)
  if(localBackend && (path==='/emu/' || path==='/debugger/')){
    if(path==='/debugger/')query.set('debugger','1')
    path=location.pathname
  }
  const hash=query.toString()
  return path+(hash?'#?'+hash:'')
}
export function finishAttempt(token:string) {
  const params=pageParams()
  if(params.get('attempt')!==token) return
  params.delete('attempt')
  history.replaceState(history.state,'',pageUrl(location.pathname,params))
}
