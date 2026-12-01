import fs from 'node:fs';
import vm from 'node:vm';
import assert from 'node:assert/strict';
import {gunzipSync} from 'node:zlib';

const html=fs.readFileSync(new URL('../../components/services/radio/radio_web.html',import.meta.url),'utf8');
assert.equal(gunzipSync(fs.readFileSync(new URL('../../components/services/radio/radio_web.html.gz',import.meta.url))).toString(),html);
const elements=new Map();
class Element {
  value='';textContent='';children=[];dataset={};style={};listeners={};
  classList={add(){},remove(){},toggle(){}};
  set id(v){this._id=v;elements.set(v,this)}get id(){return this._id}
  append(...nodes){this.children.push(...nodes)}replaceChildren(...nodes){this.children=nodes}
  setAttribute(k,v){this[k]=v}removeAttribute(k){delete this[k]}getAttribute(k){return this[k]}
  addEventListener(k,fn){this.listeners[k]=fn}focus(){}close(){}showModal(){}
  reset(){for(const k of ['name','category','url','note'])element(k).value='';element('enabled').checked=true}
}
function element(id){if(!elements.has(id)){const e=new Element();e.id=id}return elements.get(id)}
let stored=[{id:'cnr-1',name:'中国之声',url:'https://example.com/live.mp3',category:'新闻',note:''}];
let revision=1;
const requests=[],status={station_id:'cnr-1',station_name:'中国之声',state:3,volume:65,muted:false,rssi:-52,bitrate:128,title:'节目'};
const context=vm.createContext({document:{getElementById:element,createElement(){return new Element()},querySelectorAll(){return []}},
  window:{addEventListener(){}},location:{protocol:'http:',host:'radio.local'},TextEncoder,URL,Blob,confirm:()=>false,
  WebSocket:class{constructor(url){assert.equal(url,'ws://radio.local/radio/ws')}},setInterval(){},setTimeout(fn){queueMicrotask(fn)},console,
  fetch:async(url,options={})=>{
    requests.push({url,options});if(options.method==='POST')assert.equal(options.headers['X-Radio-Request'],'1');let data;
    if(url==='api/status'||url==='api/control')data=status;
    else if(url==='api/stations'){if(options.method==='POST'){const incoming=JSON.parse(options.body);if(incoming.revision!==revision)return {ok:false,status:409,json:async()=>({error:'revision_conflict'})};stored=incoming.stations;++revision}data={revision,stations:structuredClone(stored)}}
    else if(url==='api/favorites'){const incoming=JSON.parse(options.body);if(!stored.some(s=>s.id===incoming.id||s.url===incoming.url)){stored.push(incoming);++revision}data={revision,stations:structuredClone(stored)}}
    else if(url==='api/search')data={busy:false,stations:[{id:'xss',name:'<img src=x onerror=alert(1)>',url:'http://example.com/a.aac'}]};
    else throw Error('Unexpected API '+url);
    return {ok:true,status:200,json:async()=>data};
  }});
const run=s=>vm.runInContext(s,context,{filename:'radio_web.html'});
run(html.match(/<script>([\s\S]*?)<\/script>/)[1]);
await new Promise(resolve=>setImmediate(resolve));
assert.equal(element('live').textContent,'中国之声');assert.equal(element('stations').children.length,1);
run('editStation(stations[0])');element('category').value='资讯';element('note').value='测试备注';element('enabled').checked=false;element('editor').listeners.input();
await run('saveStations()');assert.equal(stored[0].category,'新闻','unapplied editor must not save');
element('editor').onsubmit({preventDefault(){}});assert.equal(stored[0].note,'','apply is draft only');
await run('saveStations()');assert.equal(stored[0].category,'资讯');assert.equal(stored[0].note,'测试备注');assert.equal(stored[0].enabled,false);
element('m3u').value='#EXTM3U\n#EXTINF:-1,重复\nhttps://example.com/live.mp3\n#EXTINF:-1 group-title="导入分类",新台\nhttp://example.com/new.aac';
await run('importM3u()');assert.equal(stored.length,1);assert.equal(element('stations').children.length,2);
run('reorder(1,0)');await run('saveStations()');assert.equal(stored[0].name,'新台');assert.equal(stored[0].category,'导入分类');
assert(!requests.some(r=>r.url==='api/import'),'M3U append must not replace remote catalog');
await run("control('volume',{value:96})");assert.equal(JSON.parse(requests.at(-1).options.body).value,96);
assert.equal(run('volumeStep({volume:65,muted:false})'),1);assert.equal(run('volumeStep({volume:96,muted:true})'),0);
run('renderStatus({...current,muted:true})');assert.equal(element('vol').textContent,'0 / 9');
element('query').value='音乐';await run('search()');assert.equal(element('results').children[0].children[0].children[0].textContent,'<img src=x onerror=alert(1)>');
run('editStation(stations[0])');element('note').value='未应用';element('editor').listeners.input();await run('favorite(searchResults[0])');assert.equal(stored.length,2);
run('resetEditor()');stored.push({id:'remote-added',name:'另一页面新增',url:'http://example.com/remote.mp3'});++revision;
const favoriteStart=requests.length;await run('favorite(searchResults[0])');assert.equal(stored.at(-1).id,'xss');assert(stored.some(s=>s.id==='remote-added'));
assert.equal(requests[favoriteStart].url,'api/favorites','favorite must be one atomic append');
run('editStation(stations[0])');element('note').value='必须保留的冲突草稿';element('editor').onsubmit({preventDefault(){}});++revision;
const originalNote=stored[0].note;await run('saveStations()');assert.equal(stored[0].note,originalNote);assert.equal(run('stations[0].note'),'必须保留的冲突草稿');assert.match(element('error').textContent,/其他页面|冲突/);assert.equal(run('dirty'),true);
assert.throws(()=>run('valid({id:"x",name:"中".repeat(32),url:"http://example.com/a.mp3"})'),/UTF-8/);
assert.equal(run('valid({id:"x",name:"x",url:"http://example.com/a.m3u8"}).url'),'http://example.com/a.m3u8');
assert(!html.includes('innerHTML'));assert.match(html,/不支持 fMP4 和加密流/);
console.log('web page: gzip, draft editing/import/reorder, save protection, UTF-8/HLS validation, volume/mute, search/favorite, safe text PASS');
