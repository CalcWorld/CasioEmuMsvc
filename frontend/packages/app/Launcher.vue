<script setup lang="ts">
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { catalog, instance, type Entry } from '../sdk'
import { languages, locale, setLocale, t } from './i18n'
import icon from '../../../CasioEmuMsvc/icon.ico'

const models = ref<Entry[]>([])
const search = ref(''), filter = ref('all'), error = ref('')
const recent = ref<string[]>(JSON.parse(localStorage.getItem('recentModels') || '[]'))
const selected = ref('')
const running = computed(() => models.value.filter(m => m.state !== 'off'))
const families: Record<number,string> = {3:'ES PLUS',4:'ClassWiz',5:'ClassWiz II',6:'5800P',7:'MathPrint',8:'Solar II',9:'EPS6800',10:'EPS6009',11:'EPS9500',12:'EPS6800',13:'MultiView'}
const filters = computed(() => [
  ['all',t('StartupUI.AllModel'),models.value.length],['active',t('StatusBar.Running'),running.value.length],
  ['recent',t('StartupUI.RecentlyUsed'),models.value.filter(m => recent.value.includes(m.id)).length]
])
const visible = computed(() => models.value.filter(m =>
  (filter.value === 'all' || (filter.value === 'active' ? m.state !== 'off' : recent.value.includes(m.id))) &&
  [m.name,m.folder,families[m.hardware]].join(' ').toLowerCase().includes(search.value.trim().toLowerCase())
).sort((a,b) => {
  if (filter.value === 'recent') return recent.value.indexOf(a.id)-recent.value.indexOf(b.id)
  const order = (m: Entry) => m.id === selected.value ? -1 : m.state !== 'off' ? 0 : m.name.startsWith('fx-') ? 1 : 2
  return order(a)-order(b) || a.name.localeCompare(b.name,'en',{numeric:true})
}))
let refreshTimer: number
async function refresh() {
  try {
    const result = await catalog()
    models.value = result.models
    selected.value = result.selected
    error.value = ''
  } catch { error.value = 'Web.Retry' }
}
onMounted(() => { refresh(); refreshTimer = window.setInterval(refresh,2500) })
onUnmounted(() => clearInterval(refreshTimer))
const windows = new Map<string,Window>()
function open(m: Entry) {
  recent.value = [m.id,...recent.value.filter(id => id !== m.id)].slice(0,12)
  localStorage.setItem('recentModels',JSON.stringify(recent.value))
  const old = windows.get(m.id)
  if (old && !old.closed && m.state === 'running') { old.focus(); return }
  const h = Math.min(890,screen.availHeight-100)
  const url = '/emu/?id='+m.id
  const popup = window.open(url,'emu-'+m.id,'popup,width='+Math.round(h*m.width/m.height)+',height='+h)
  if (popup) { windows.set(m.id,popup); popup.focus() }
  else location.assign(url)
}
async function stop(m: Entry) {
  try {
    await instance(m.id,false)
    windows.get(m.id)?.close()
    windows.delete(m.id)
    await refresh()
  } catch { error.value = 'Web.StopFailed' }
}
</script>

<template>
  <main class="launcher">
    <header><strong><img :src="icon" width="34" height="34" alt="">CasioEmu</strong>
      <select :value="locale" :aria-label="t('Ui.ChangeLang')" @change="setLocale(($event.target as HTMLSelectElement).value)">
        <option v-for="lang in languages" :key="lang.id" :lang="lang.id.replace('_','-')" :value="lang.id">{{ lang.name }}</option>
      </select>
    </header>
    <section class="library">
      <div class="heading">
        <h1>{{ t('StartupUI.ChooseModelHint').replace(/\s*[:：]$/, '') }}</h1>
        <label><svg viewBox="0 0 24 24" width="18" stroke="currentColor" stroke-width="2" fill="none"><circle cx="10" cy="10" r="7"/><path d="M15 15l6 6"/></svg>
          <input v-model="search" type="search" :placeholder="t('Web.Search')" :aria-label="t('Web.Search')">
        </label>
      </div>
      <nav><button v-for="[key,text,count] in filters" :key="key" :class="{chosen:filter===key}" @click="filter=String(key)">{{ text }} <small>{{ count }}</small></button></nav>
      <p v-if="error" role="alert">{{ t(error) }}</p>
      <p v-else-if="!visible.length">{{ t(models.length ? 'Web.Empty' : 'Web.NoModels') }}</p>
      <section class="cards">
        <article v-for="m in visible" :key="m.id" :class="{running:m.state!=='off'}">
          <button class="choose" :title="m.folder" @click="open(m)" :disabled="m.state==='closing'">
            <span class="photo">
              <span :style="{aspectRatio:m.width+'/'+m.height}">
                <img loading="lazy" :src="'/panel?id='+m.id" alt="" :class="{board:m.board}">
              </span>
            </span>
            <span class="info">
              <small>{{ families[m.hardware] }} · {{ m.real ? 'REAL' : 'EMU' }}</small>
              <b>{{ m.name }}</b>
              <span class="folder">{{ m.folder }}</span>
              <span class="launch">{{ t(m.state==='off'?'Files.Open':m.state==='running'?'Web.Enter':m.state==='closing'?'Web.Stopping':'Web.Starting') }} ↗</span>
            </span>
          </button>
          <button v-if="m.state!=='off'" class="stop" @click="stop(m)" :disabled="m.state==='closing'">{{ t('CallAnalysis.Stop') }}</button>
        </article>
      </section>
    </section>
  </main>
</template>
