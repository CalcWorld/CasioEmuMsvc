import type { Variable } from '@divkitframework/divkit/client'
import { watch } from 'vue'
import { darkMode } from './preferences'
import { oneDark } from '@codemirror/theme-one-dark'
import { Compartment, EditorState, type Extension } from '@codemirror/state'
import { EditorView, keymap, lineNumbers, highlightActiveLine } from '@codemirror/view'
import { defaultKeymap, history, historyKeymap, indentWithTab } from '@codemirror/commands'
import { bracketMatching, syntaxHighlighting, defaultHighlightStyle } from '@codemirror/language'

export function createEditor(root:ShadowRoot,variable:Variable,language:Extension,submit?:()=>void){
  const colors=new Compartment()
  const highlight=()=>darkMode.value?oneDark:syntaxHighlighting(defaultHighlightStyle)
  const view=new EditorView({
    root,parent:root,doc:variable.getValue(),
    extensions:[
      lineNumbers(),history(),highlightActiveLine(),bracketMatching(),EditorState.tabSize.of(4),
      language,colors.of(highlight()),
      keymap.of([
        {key:'Mod-Enter',run:()=>{submit?.();return !!submit}},
        ...defaultKeymap,...historyKeymap,indentWithTab
      ]),
      EditorView.updateListener.of(update=>{
        if(update.docChanged){
          const text=update.state.doc.toString()
          if(variable.getValue()!==text)variable.setValue(text)
        }
      }),
      EditorView.theme({
        '&':{height:'100%',fontSize:'14px',background:'var(--field)',color:'var(--text)',
          border:'1px solid var(--outline)',borderRadius:'3px',overflow:'hidden',boxSizing:'border-box'},
        '&.cm-focused':{outline:'none',borderColor:'var(--accent)'},
        '.cm-scroller':{fontFamily:'Consolas,monospace',overflow:'auto'},
        '.cm-gutters':{background:'var(--subtle)',color:'var(--caption)',borderRight:'1px solid var(--line)'},
        '.cm-activeLine':{background:'var(--hover)'}
      })
    ]
  })
  const unwatch=watch(darkMode,()=>view.dispatch({effects:colors.reconfigure(highlight())}))
  const unsubscribe=variable.subscribe(text=>{
    if(text!==view.state.doc.toString())
      view.dispatch({changes:{from:0,to:view.state.doc.length,insert:text}})
  })
  return {input:view.contentDOM,destroy(){unwatch();unsubscribe();view.destroy()}}
}
