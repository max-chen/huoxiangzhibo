// Offline DOM smoke checks. No browser, remote requests, platform or credentials.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const test = require('node:test');

class Element {
  constructor(tag='div') {
    this.tagName=tag; this.children=[]; this.dataset={}; this.listeners={};
    this.value=''; this.checked=false; this.files=[]; this._text=''; this.className='';
    this.classList={toggle:()=>{}, remove:()=>{}, add:()=>{}};
  }
  set textContent(value) { this._text=String(value); this.children=[]; }
  get textContent() { return this._text + this.children.map(c=>c.textContent).join(' '); }
  append(...children) { for(const c of children) this.insertBefore(c,null); }
  insertBefore(child,anchor) {
    child.remove(); const index=anchor?this.children.indexOf(anchor):this.children.length;
    this.children.splice(index,0,child); child.parent=this;
  }
  remove() { if(this.parent){const list=this.parent.children; list.splice(list.indexOf(this),1); this.parent=null;} }
  replaceChildren(...children) { for(const c of [...this.children]) c.remove(); this._text=''; this.append(...children); }
  replaceWith(child) { const parent=this.parent; parent.insertBefore(child,this); this.remove(); }
  get firstElementChild(){return this.children[0]||null;}
  get nextElementSibling(){if(!this.parent)return null;const list=this.parent.children;return list[list.indexOf(this)+1]||null;}
  querySelectorAll(selector){return this.children.filter(c=>c.className===selector.slice(1));}
  querySelector(selector){return this.querySelectorAll(selector)[0]||null;}
  addEventListener(type,listener){this.listeners[type]=listener;}
  setAttribute(){}
}

function setup(){
  const html=fs.readFileSync(path.join(__dirname,'../core/danmaku/dashboard.html'),'utf8');
  const nodes=new Map([...html.matchAll(/\bid="([^"]+)"/g)].map(m=>[m[1],new Element()]));
  nodes.get('eventFilter').value='all';nodes.get('showSkipped').checked=true;
  const context=vm.createContext({
    document:{getElementById:id=>{assert(nodes.has(id),`missing DOM id ${id}`);return nodes.get(id);},createElement:tag=>new Element(tag)},
    window:{addEventListener:()=>{},confirm:()=>false},
    fetch:async()=>{throw Error('offline fixture');},AbortSignal,setTimeout:()=>{},Date,FormData,
  });
  const script=html.match(/<script>([\s\S]*?)<\/script>/)[1];new vm.Script(script).runInContext(context);
  const base={username:'<img src=x onerror=evil()>',user_id:'18446744073709551615',source:'fixture',room_id:'123',
              received_at:1,updated_at:1,reason:'',reply:'',backend:'',event_id:'123'};
  const fixture={limit:300,counts:{received:1,replies:1,played:0,skipped:0},storage:{persistent:true,max_records:10000,retention_days:7},
    runtime:{room_id:'123',model:'fixture',local_audio:false,source:'live',collector_source:'browser_visible_comments',collector_connected:true},
    event_counts:{danmaku:1,enter:1,gift_units:3,gift_unknown:1},
    viewers:[{id:'v',user_id:base.user_id,username:base.username,room_id:'123',comments:1,entries:1,gift_units:3,gift_unknown:1,first_seen:1,last_seen:2}],
    records:[{...base,id:'c',type:'danmaku',content:'多少钱',status:'replied',reply:'<script>evil()</script>'},
             {...base,id:'e',type:'enter',content:'进入直播间',status:'recorded'},
             {...base,id:'g',type:'gift',content:'送出玫瑰',status:'recorded',gift:{name:'玫瑰',quantity:3,increment:2,count_status:'连击新增',repeat_end:false,unit_diamonds:null}},
             {...base,id:'u',type:'gift',content:'送出未知礼物',status:'recorded',gift:{name:'未知礼物',quantity:null,increment:null,count_status:'待核实',repeat_end:false,unit_diamonds:null}}],
  };
  context.fixture=fixture;vm.runInContext('snapshot=fixture;render()',context);
  return {nodes,context};
}

test('render author IDs, entries, gifts, uncertainty and AI conversations safely',()=>{
  const {nodes}=setup();assert.equal(nodes.get('comments').children.length,4);
  assert.match(nodes.get('comments').textContent,/18446744073709551615/);
  assert.match(nodes.get('comments').textContent,/新增 2/);
  assert.match(nodes.get('comments').textContent,/待核实/);
  assert.match(nodes.get('dialogues').textContent,/<script>evil\(\)<\/script>/);
  assert.equal(nodes.get('dialogues').children.length,1);
  assert.equal(nodes.get('eventEntries').textContent,'1');
  assert.match(nodes.get('sourceCoverage').textContent,/不提供完整进场/);
  assert.match(nodes.get('retention').textContent,/重启保留/);
});

test('event type filter, author search and unchanged card reuse',()=>{
  const {nodes,context}=setup();const original=nodes.get('comments').children[0];
  vm.runInContext('render()',context);assert.equal(nodes.get('comments').children[0],original);
  nodes.get('eventFilter').value='enter';nodes.get('eventFilter').listeners.change();
  assert.equal(nodes.get('comments').children.length,1);assert.equal(nodes.get('comments').children[0].dataset.id,'e');
  nodes.get('eventFilter').value='all';nodes.get('search').value='18446744073709551615';vm.runInContext('render()',context);
  assert.equal(nodes.get('comments').children.length,4);
  nodes.get('search').value='not-present';nodes.get('search').listeners.input();
  assert.equal(nodes.get('comments').children[0].className,'empty');
  assert.equal(nodes.get('viewers').children[0].className,'empty');
});
