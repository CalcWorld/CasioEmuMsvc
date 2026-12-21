import type { Variable } from '@divkitframework/divkit/client'
import { EditorState, type Extension } from '@codemirror/state'
import { EditorView, keymap, lineNumbers, highlightActiveLine } from '@codemirror/view'
import { defaultKeymap, history, historyKeymap, indentWithTab } from '@codemirror/commands'
import { bracketMatching, syntaxHighlighting, defaultHighlightStyle } from '@codemirror/language'

export function createEditor(root:ShadowRoot,variable:Variable,language:Extension,submit?:()=>void){
  const view=new EditorView({
    root,parent:root,doc:variable.getValue(),
    extensions:[
      lineNumbers(),history(),highlightActiveLine(),bracketMatching(),EditorState.tabSize.of(4),
      language,syntaxHighlighting(defaultHighlightStyle),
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
        '&':{height:'100%',fontSize:'14px',background:'#f9fcfb',color:'#183833',
          border:'1px solid #bcd4ce',borderRadius:'3px',overflow:'hidden',boxSizing:'border-box'},
        '&.cm-focused':{outline:'none',borderColor:'#176d61'},
        '.cm-scroller':{fontFamily:'Consolas,monospace',overflow:'auto'},
        '.cm-gutters':{background:'#eef5f3',color:'#64827c',borderRight:'1px solid #dce9e5'},
        '.cm-activeLine':{background:'#e9f4f0'}
      })
    ]
  })
  const unsubscribe=variable.subscribe(text=>{
    if(text!==view.state.doc.toString())
      view.dispatch({changes:{from:0,to:view.state.doc.length,insert:text}})
  })
  return {input:view.contentDOM,destroy(){unsubscribe();view.destroy()}}
}
