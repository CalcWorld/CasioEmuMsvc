// UI parameters stay out of HTTP cache keys. Accept previous bookmarked URLs.
export function pageParams() {
  return new URLSearchParams(location.hash.startsWith('#?')?location.hash.slice(2):location.search)
}
export function pageUrl(path:string,params:URLSearchParams|Record<string,string>) {
  const query=new URLSearchParams(params).toString()
  return path+(query?'#?'+query:'')
}
export function finishAttempt(token:string) {
  const params=pageParams()
  if(params.get('attempt')!==token) return
  params.delete('attempt')
  history.replaceState(history.state,'',pageUrl(location.pathname,params))
}
