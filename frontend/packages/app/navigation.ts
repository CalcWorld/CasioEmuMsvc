// UI parameters stay out of HTTP cache keys. Accept previous bookmarked URLs.
export function pageParams(url:Pick<Location,'hash'|'search'>=location) {
  return new URLSearchParams(url.hash.startsWith('#?')?url.hash.slice(2):url.search)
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
