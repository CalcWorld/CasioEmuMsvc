// Same key=value format and escapes as Gui/Localization.h.
export function parseLocale(raw:string) {
  const messages:Record<string,string> = Object.create(null)
  const escapes:Record<string,string> = {n:'\n',r:'\r',t:'\t'}
  for (const line of raw.split('\n')) {
    const split = line.indexOf('=')
    if (split < 1 || line.trimStart().startsWith('#')) continue
    const key = line.slice(0,split).trim()
    if (key.startsWith('R"(') || key==='placeholder2' || key.endsWith('|plural')) continue
    messages[key] = line.slice(split+1).trim().replace(/\\(.)/g,(_,c)=>escapes[c] ?? c)
  }
  return messages
}

export function matchLocale(ids:string[], preferences:readonly string[]) {
  for (const pref of preferences) {
    const lang = pref.toLowerCase().split(/[-_]/)[0]
    const id = ids.find(id=>id===pref.replace('-','_')) ?? ids.find(id=>id.startsWith(lang+'_'))
    if (id) return id
  }
  return 'en_US'
}
