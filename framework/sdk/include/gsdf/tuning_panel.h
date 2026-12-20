// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: the tuning panel -- a tuning build's plugin window shows its tuning rows and inner readouts.
//
// Read <gsdf/tuning.h> first (what a tuning build is) and <gsdf/tuning_readouts.h> (what a readout is). In a tuning
// build of a plugin that names its tuning table (GSDF_TUNING_TABLE), the wrapper shows both in the plugin's own window,
// so the owner tunes by hand inside the plugin while it plays:
//
//   - A web page (GSDF_UI_HTML, a gsdf_add_ui folder, or the generated fallback page): panelScript() is appended to
//     the bridge script the webview injects before the page's own scripts (tuning_controls.h redefines bridgeScript
//     for the wrapper, as it redefines kDesc, so every format and the standalone get it; the page's HTML is not
//     touched). It lays a small collapsible panel over the page's top right corner, inside a shadow root so neither
//     side's CSS reaches the other: a "tuning build" label, then per tuning row its name, a slider and a number box
//     over the row's range, with its unit. A move is gsdf.begin / gsdf.set / gsdf.end on the row's host parameter --
//     the page bridge every page control uses -- so the host records it as automation and undo like its own
//     controls, the DSP hears it from the next block, and kept.txt follows; a change made by the host (automation,
//     undo, a preset) comes back through gsdf.on and moves the slider. Below the rows, each readout: its name, a line
//     of its last ~2 seconds over a bar of its current value across the row's min..max, and the number with its
//     unit. No network, no file: the script, its CSS and its drawing are all in this string.
//   - The SDK-drawn editor: the rows are host parameters in the group "tune", so the generic editor already lists
//     them as a "tune" section of sliders; readoutText() is the readouts as lines of text, which the editor shows in
//     a strip under the rows (EditorHost::tuningReadouts, gfx/native_editor.h).
//
// The wrapper sends the readouts to the page on the editor's clock: readoutDefsScript() once per page (names, ranges
// and units), then readoutValuesScript() whenever a value moved. They call window.__gsdfTuningPanel, the panel's own
// object (not a member of window.gsdf: a plugin's page never needs it).
//
// [main-thread]: everything here.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

#include "gui.h"  // jsNumber, escapeForJs
#include "tuning.h"
#include "tuning_readouts.h"

namespace gsdf {
namespace tuningctl {

/** The panel's element id in the page, and a string only a build with the panel carries: the tests look for it in
 *  the bridge script and in the built binaries. */
constexpr const char* kPanelMarker = "gsdf-tuning-panel";

/** The panel's script, appended to the bridge script: `rows` (n of them) are the tuning table, shown as the host
 *  parameters from index `firstIndex` on (the plugin's own parameter count). Static per plugin: the readouts arrive
 *  later, from the editor's clock. */
inline std::string panelScript(const TuningValue* rows, size_t n, int firstIndex) {
  std::string js = "(function(){var rows=[";
  for (size_t r = 0; r < n; ++r) {
    char idx[16], mn[40], mx[40], df[40];
    std::snprintf(idx, sizeof(idx), "%d", firstIndex + (int) r);
    jsNumber(mn, sizeof(mn), (double) rows[r].min);
    jsNumber(mx, sizeof(mx), (double) rows[r].max);
    jsNumber(df, sizeof(df), (double) rows[r].value);
    if (r) js += ",";
    js += "{i:";
    js += idx;
    js += ",n:'" + escapeForJs(rows[r].name) + "',min:" + mn + ",max:" + mx + ",def:" + df + ",unit:'" +
          escapeForJs(rows[r].unit) + "'}";
  }
  js += "];var MARK='";
  js += kPanelMarker;
  js += "';\n";
  // The model: the rows' values and the readouts, and every way they move. Plain ES5 with no DOM, so the tests run it
  // in the SDK's own JavaScript engine (<gsdf/javascript.h>) against a stand-in bridge.
  js += R"JS(if(window.top!==window)return;
var g=window.gsdf;if(!g||window.__gsdfTuningPanel)return;
var HIST=64;
var S={rows:rows,values:[],readouts:[],readoutValues:[],history:[],open:true};
for(var r0=0;r0<rows.length;r0++){var v0=g.get(rows[r0].i);S.values.push(typeof v0==='number'?v0:rows[r0].def);}
function rowOf(i){for(var q=0;q<rows.length;q++)if(rows[q].i===i)return q;return -1;}
function clamp(q,v){var w=rows[q];v=Number(v);if(v!==v)v=S.values[q];return v<w.min?w.min:(v>w.max?w.max:v);}
var held=[];
var P={state:S,
grab:function(q){if(!rows[q]||held[q])return;held[q]=true;g.begin(rows[q].i);},
drag:function(q,v){if(!rows[q])return;v=clamp(q,v);S.values[q]=v;g.set(rows[q].i,v);drawRow(q);},
release:function(q){if(!rows[q]||!held[q])return;held[q]=false;g.end(rows[q].i);},
type:function(q,v){P.grab(q);P.drag(q,v);P.release(q);},
defs:function(list){S.readouts=list||[];S.readoutValues=[];S.history=[];
for(var j=0;j<S.readouts.length;j++){S.readoutValues.push(null);S.history.push([]);}buildReadouts();},
values:function(list){for(var j=0;j<S.readouts.length;j++){
var v=(list&&j<list.length&&typeof list[j]==='number')?list[j]:null;S.readoutValues[j]=v;
var h=S.history[j];h.push(v);if(h.length>HIST)h.shift();}drawReadouts();},
toggle:function(){S.open=!S.open;drawOpen();}};
g.on(function(vals,i,v){var q=rowOf(i);if(q<0)return;S.values[q]=v;drawRow(q);});
window.__gsdfTuningPanel=P;
)JS";
  // HIST: 64 values, about two seconds at the editor's ~30 Hz clock (the 33 ms tick every wrapper's editor runs).
  //
  // The view. Sizes: a name column of 108 px, the SDK-drawn editor's own (GenericEditor::kLabelWidth), so a name like
  // duck_release_ms fits; 300 px wide and 20 px a row, so a two-row table and a readout take the top right 300 x ~110 px
  // of the default 700 x 420 window (GSDF_UI_WIDTH, GSDF_UI_HEIGHT), and a click on the label folds it to one line.
  // Colours: bone lines and text on black, the GSDF house look, with the label in amber so a tuning build is never
  // mistaken for the release. A number box keeps its keys (stopPropagation): the bridge forwards character keys the
  // page did not take to the host, and from inside a shadow root it sees the panel, not the box.
  js += R"JS(var D=null;
function fmt(v){if(typeof v!=='number'||v!==v)return '\u2013';var a=Math.abs(v);
return v.toFixed(a>=1000?0:(a>=100?1:(a>=10?2:3)));}
function el(t,c,txt){var e=document.createElement(t);if(c)e.className=c;if(txt!==undefined)e.textContent=txt;return e;}
var CSS=':host{all:initial}'+
'.p{font:11px/1.35 ui-monospace,Menlo,Consolas,monospace;color:#e8e4da;background:rgba(0,0,0,.92);'+
'border:1px solid #e8e4da;width:300px;box-sizing:border-box;-webkit-user-select:none;user-select:none}'+
'.h{display:flex;align-items:center;justify-content:space-between;padding:2px 6px;cursor:pointer}'+
'.t{color:#ffb000;letter-spacing:.04em}.x{color:#e8e4da;width:14px;text-align:center}'+
'.b{padding:2px 6px 6px;border-top:1px solid rgba(232,228,218,.35)}'+
'.r,.o{display:grid;gap:4px;align-items:center;height:20px}.r{grid-template-columns:108px 1fr 52px 24px}'+
'.o{grid-template-columns:108px 80px 1fr;height:18px}'+
'.n{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.u{color:rgba(232,228,218,.6);overflow:hidden}'+
'input[type=range]{width:100%;margin:0;height:12px;accent-color:#ffb000}'+
'input[type=number]{width:100%;box-sizing:border-box;height:16px;margin:0;padding:0 2px;font:inherit;'+
'color:#e8e4da;background:#000;border:1px solid rgba(232,228,218,.5);-moz-appearance:textfield}'+
'input[type=number]::-webkit-inner-spin-button,input[type=number]::-webkit-outer-spin-button{-webkit-appearance:none;margin:0}'+
'.s{margin:6px 0 2px;color:rgba(232,228,218,.6)}canvas{width:80px;height:14px;display:block}'+
'.v{text-align:right;white-space:nowrap}';
function keep(e){e.stopPropagation();}
function makeRow(q){var w=rows[q],line=el('div','r'),lab=el('span','n',w.n),rg=el('input'),num=el('input');
lab.title='tune \u00b7 '+w.n+' (double-click the slider: the table\'s value)';
rg.type='range';rg.min=String(w.min);rg.max=String(w.max);rg.step=w.max>w.min?String((w.max-w.min)/1000):'any';
num.type='number';num.step='any';num.min=String(w.min);num.max=String(w.max);
rg.addEventListener('pointerdown',function(){P.grab(q);});
rg.addEventListener('input',function(){P.grab(q);P.drag(q,parseFloat(rg.value));});
rg.addEventListener('pointerup',function(){P.release(q);});
rg.addEventListener('change',function(){P.release(q);});
rg.addEventListener('blur',function(){P.release(q);});
rg.addEventListener('dblclick',function(){P.type(q,w.def);});
num.addEventListener('change',function(){P.type(q,parseFloat(num.value));});
num.addEventListener('keydown',function(e){keep(e);if(e.key==='Enter')num.blur();});
num.addEventListener('keyup',keep);
line.appendChild(lab);line.appendChild(rg);line.appendChild(num);line.appendChild(el('span','u',w.unit));
D.body.appendChild(line);D.rows.push({rg:rg,num:num});}
function drawRow(q){if(!D||!D.rows[q])return;var e=D.rows[q],v=S.values[q];e.rg.value=String(v);
if(D.root.activeElement!==e.num)e.num.value=String(Number(v.toPrecision(6)));}
function buildReadouts(){if(!D)return;D.ro.innerHTML='';D.cells=[];if(!S.readouts.length)return;
D.ro.appendChild(el('div','s','readouts'));
for(var j=0;j<S.readouts.length;j++){var d=S.readouts[j],line=el('div','o'),c=el('canvas'),val=el('span','v');
var dpr=window.devicePixelRatio||1;c.width=Math.round(80*dpr);c.height=Math.round(14*dpr);
var lab=el('span','n',d.name);lab.title=d.name+': '+fmt(d.min)+' to '+fmt(d.max)+(d.unit?' '+d.unit:'');
line.appendChild(lab);line.appendChild(c);line.appendChild(val);D.ro.appendChild(line);D.cells.push({c:c,val:val});}
drawReadouts();}
function drawReadouts(){if(!D||!D.cells)return;for(var j=0;j<D.cells.length&&j<S.readouts.length;j++){
var d=S.readouts[j],cell=D.cells[j],v=S.readoutValues[j];cell.val.textContent=fmt(v)+(d.unit?' '+d.unit:'');
var c=cell.c,x=c.getContext&&c.getContext('2d');if(!x)continue;var W=c.width,H=c.height,span=d.max-d.min;
var y=function(u){var t=span>0?(u-d.min)/span:0;t=t<0?0:(t>1?1:t);return H-1-t*(H-2);};
x.clearRect(0,0,W,H);x.fillStyle='rgba(232,228,218,.12)';x.fillRect(0,0,W,H);
if(typeof v==='number'){x.fillStyle='rgba(255,176,0,.28)';var t=span>0?(v-d.min)/span:0;t=t<0?0:(t>1?1:t);
x.fillRect(0,0,Math.round(W*t),H);}
var h=S.history[j],dx=W/(HIST-1),o=HIST-h.length,on=false;x.strokeStyle='#e8e4da';x.lineWidth=Math.max(1,H/14);
x.beginPath();for(var k=0;k<h.length;k++){if(typeof h[k]!=='number'){on=false;continue;}
var px=(o+k)*dx,py=y(h[k]);if(on)x.lineTo(px,py);else{x.moveTo(px,py);on=true;}}x.stroke();}}
function drawOpen(){if(!D)return;D.body.style.display=S.open?'':'none';D.x.textContent=S.open?'\u2212':'+';}
function mount(){if(D||!document.documentElement)return;
var host=el('div');host.id=MARK;host.style.cssText='position:fixed;top:6px;right:6px;z-index:2147483647';
var root=host.attachShadow?host.attachShadow({mode:'open'}):host;var st=el('style');st.textContent=CSS;
root.appendChild(st);var p=el('div','p'),head=el('div','h'),x=el('span','x');
head.appendChild(el('span','t','tuning build'));head.appendChild(x);head.title='tuning build: not the release';
head.addEventListener('click',function(){P.toggle();});p.appendChild(head);var body=el('div','b');p.appendChild(body);
D={host:host,root:root.activeElement!==undefined?root:document,body:body,x:x,rows:[],ro:el('div'),cells:[]};
for(var q=0;q<rows.length;q++)makeRow(q);body.appendChild(D.ro);root.appendChild(p);
document.documentElement.appendChild(host);for(q=0;q<rows.length;q++)drawRow(q);buildReadouts();drawOpen();}
if(typeof document!=='undefined'){if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',mount);
else mount();}
})();
)JS";
  return js;
}

/** The page call that names the readouts of `board`: once per page, before their values. */
inline std::string readoutDefsScript(const TuningReadoutBoard& board) {
  std::string js = "if(window.__gsdfTuningPanel)window.__gsdfTuningPanel.defs([";
  for (int i = 0; i < board.count; ++i) {
    const TuningReadout* row = board.rows[i];
    char mn[40], mx[40];
    jsNumber(mn, sizeof(mn), row ? (double) row->min : 0.0);
    jsNumber(mx, sizeof(mx), row ? (double) row->max : 0.0);
    if (i) js += ",";
    js += "{name:'" + escapeForJs(row ? row->name : "") + "',min:" + mn + ",max:" + mx + ",unit:'" +
          escapeForJs(row ? row->unit : "") + "'}";
  }
  js += "]);";
  return js;
}

/** The page call with the readouts' newest values (null for one not written yet, or not a number). */
inline std::string readoutValuesScript(const TuningReadoutBoard& board) {
  std::string js = "if(window.__gsdfTuningPanel)window.__gsdfTuningPanel.values([";
  for (int i = 0; i < board.count; ++i) {
    const float v = board.values[i].load(std::memory_order_relaxed);
    if (i) js += ",";
    if (std::isfinite(v)) {
      char num[40];
      jsNumber(num, sizeof(num), (double) v);
      js += num;
    } else {
      js += "null";
    }
  }
  js += "]);";
  return js;
}

/** The readouts of `board` as text for the SDK-drawn editor: one line each, "name  value unit" (a dash for a value
 *  not written yet); empty when there are none. */
inline std::string readoutText(const TuningReadoutBoard& board) {
  std::string text;
  for (int i = 0; i < board.count; ++i) {
    const TuningReadout* row = board.rows[i];
    const float v = board.values[i].load(std::memory_order_relaxed);
    char num[48];
    if (std::isfinite(v)) std::snprintf(num, sizeof(num), "%.2f", (double) v);
    else std::snprintf(num, sizeof(num), "%s", "\xE2\x80\x93");  // U+2013 EN DASH, as the page shows it
    if (i) text += "\n";
    text += row && row->name ? row->name : "";
    text += "  ";
    text += num;
    if (row && row->unit && row->unit[0]) {
      text += " ";
      text += row->unit;
    }
  }
  return text;
}

}  // namespace tuningctl
}  // namespace gsdf
