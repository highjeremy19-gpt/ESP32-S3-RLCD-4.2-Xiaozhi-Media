/* Real Chrome, isolated context, real embedded HTML; device APIs/WS are mocked.
 * RADIO_PLAYWRIGHT_MODULE, RADIO_CHROME_PATH, RADIO_BROWSER_ARTIFACTS override
 * local tooling/artifact paths. Never connects to or flashes an ESP device. */
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const assert = require('node:assert/strict');
const {chromium} = require(process.env.RADIO_PLAYWRIGHT_MODULE || 'E:/ESP32-RLCD-4.2/artifacts/radio-preview-tools/node_modules/playwright');
const root = path.resolve(__dirname,'../..');
const artifacts = process.env.RADIO_BROWSER_ARTIFACTS || path.resolve(root,'../artifacts/radio-web-browser');
fs.mkdirSync(artifacts,{recursive:true});
const gzip = fs.readFileSync(path.join(root,'components/services/radio/radio_web.html.gz'));
const evil = '<img src=x onerror="window.radioXss=1">';
let stored, state, controls, saves, imports, searches, favorites, revision;
function reset(){
  stored=[{id:'cnr-1',name:'中国之声',url:'https://example.com/one.mp3',category:'新闻',note:''},
    {id:'music',name:'音乐广播',url:'https://example.com/two.aac',category:'音乐',note:''}];
  state={station_id:'cnr-1',station_name:'中国之声',title:'晚间节目',state:3,volume:65,rssi:-52,bitrate:128,battery:85,version:1};
  controls=[];saves=[];imports=[];searches=[];favorites=[];revision=1;
}
reset();
const server=http.createServer(async(req,res)=>{
  try{
    if(req.url==='/favicon.ico'){res.writeHead(204);res.end();return;}
    if(req.url==='/radio/'||req.url==='/radio/index.html'){
      res.writeHead(200,{'Content-Type':'text/html; charset=utf-8','Content-Encoding':'gzip'});res.end(gzip);return;
    }
    let text='';for await(const chunk of req)text+=chunk;
    const action=req.url.split('/').at(-1);
    if(req.method==='POST')assert.equal(req.headers['x-radio-request'],'1');
    let response;
    if(action==='status')response=state;
    else if(action==='control'){
      let control=JSON.parse(text);controls.push(control);
      if(control.action==='volume'){
        state.muted=control.value===0;
        if(control.value>0)state.volume=control.value;
      }
      if(control.action==='next'){state.station_id='music';state.station_name='音乐广播';}
      if(control.action==='pause')state.state=4;
      if(control.action==='play')state.state=3;
      if(control.action==='play_id'){const s=stored.find(s=>s.id===control.id);if(s){state.station_id=s.id;state.station_name=s.name;}}
      ++state.version;response=state;
    } else if(action==='stations'){
      if(req.method==='POST'){const incoming=JSON.parse(text);if(incoming.revision!==revision){res.writeHead(409,{'Content-Type':'application/json'});res.end(JSON.stringify({error:'revision_conflict'}));return;}stored=incoming.stations;++revision;saves.push(structuredClone(stored));}
      response={revision,stations:stored};
    } else if(action==='favorites'){
      const item=JSON.parse(text);favorites.push(item);if(!stored.some(s=>s.id===item.id||s.url===item.url)){stored.push(item);++revision;}
      response={revision,stations:stored};
    } else if(action==='import'){
      imports.push(text);stored=[{id:'import-1',name:'导入电台',url:'https://example.com/import.mp3'}];response=stored;
    } else if(action==='search'){
      if(req.method==='POST')searches.push(JSON.parse(text));
      response={busy:false,stations:[{id:'found',name:evil,url:'https://example.com/found.aac',category:'国内电台'}]};
    } else {res.writeHead(404);res.end();return;}
    res.writeHead(200,{'Content-Type':'application/json'});res.end(JSON.stringify(response));
  }catch(error){res.writeHead(500,{'Content-Type':'application/json'});res.end(JSON.stringify({error:error.message}));}
});

const report={boundary:'Real isolated Chrome renders firmware gzip page. REST and WebSocket are mocked; no ESP32/device, decoding, firmware HTTP handlers or live network tested.',started:new Date().toISOString(),scenes:[]};
let browser;
(async()=>{
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  const url=`http://127.0.0.1:${server.address().port}/radio/`;
  browser=await chromium.launch({executablePath:process.env.RADIO_CHROME_PATH||'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true});
  report.chrome=browser.version();
  for(const [name,viewport] of [['desktop',{width:1280,height:900}],['mobile',{width:375,height:812}]]){
    reset();const context=await browser.newContext({viewport});
    const page=await context.newPage();const errors=[];let socket;
    page.on('pageerror',e=>errors.push(e.message));
    page.on('console',message=>{if(message.type()==='error')errors.push(message.text());});
    const expectedDialogs=[];
    page.on('dialog',async d=>{const accept=expectedDialogs.shift();if(accept===undefined)errors.push('Unexpected dialog: '+d.message());await(accept?d.accept():d.dismiss());});
    await page.routeWebSocket('**/radio/ws',ws=>{socket=ws;});
    const checks=[];
    async function check(label,fn){await fn();checks.push(label);}
    async function noOverflow(){assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),name+' horizontal overflow');}
    async function until(predicate,label){for(let i=0;i<250&&!predicate();++i)await new Promise(r=>setTimeout(r,20));assert(predicate(),label);}
    async function saveDraft(){const before=saves.length;await page.locator('#save').click();await until(()=>saves.length===before+1,'save request completed');await page.waitForFunction(()=>document.getElementById('save').disabled&&document.getElementById('save-state').textContent.includes('与设备列表同步'));}
    await page.goto(url);await page.locator('#live').filter({hasText:'中国之声'}).waitFor();
    await check('preview layout, initial status and station list',async()=>{
      assert.equal(await page.locator('#stations .entry').count(),2);
      await page.getByRole('heading',{name:'电台与播放设置',exact:true}).waitFor();
      assert.equal(await page.locator('#editor').count(),1);await noOverflow();
    });
    await page.screenshot({path:path.join(artifacts,`${name}-initial.png`),fullPage:true});
    await check('global volume and playback controls',async()=>{
      await page.locator('#volume').press('End');await page.locator('#volume').press('ArrowLeft');
      await page.waitForFunction(()=>document.getElementById('vol').textContent==='8 / 9');
      assert(controls.some(c=>c.action==='volume'&&c.value===96));
      await page.locator('#volume').press('Home');
      await until(()=>state.muted===true,'mute request completed');
      assert.equal(state.volume,96,'mute preserves remembered hardware volume');
      await page.waitForFunction(()=>document.getElementById('vol').textContent==='0 / 9');
      await page.locator('#volume').press('ArrowRight');
      await until(()=>state.muted===false&&state.volume===68,'unmute selects step 1');
      await page.waitForFunction(()=>document.getElementById('vol').textContent==='1 / 9');
      await page.locator('[data-control=next]').click();
      await page.locator('#live').filter({hasText:'音乐广播'}).waitFor();
      await page.locator('#toggle').click();
      await page.locator('#meta').filter({hasText:'已暂停'}).waitFor();
      await page.locator('#toggle').click();await page.locator('#meta').filter({hasText:'播放中'}).waitFor();
    });
    await check('editor draft survives WS; category/note applied and saved',async()=>{
      await page.locator('#stations .entry').first().getByRole('button',{name:'编辑',exact:true}).click();
      await page.locator('#name').fill('新闻测试台');await page.locator('#category').fill('资讯');
      await page.locator('#note').fill('浏览器测试备注');await page.locator('#enabled').uncheck();
      assert(socket);socket.send(JSON.stringify({...state,title:'编辑中收到物理按键同步',version:30}));
      await page.locator('#meta').filter({hasText:'编辑中收到物理按键同步'}).waitFor();
      assert.equal(await page.locator('#name').inputValue(),'新闻测试台');
      assert.equal(saves.length,0);
      await page.locator('#save').click();assert.equal(saves.length,0);
      await page.locator('#apply').click();assert.equal(stored[0].name,'中国之声');
      await saveDraft();
      assert.equal(saves.at(-1)[0].category,'资讯');assert.equal(saves.at(-1)[0].note,'浏览器测试备注');assert.equal(stored[0].enabled,false);assert(await page.locator('#stations .entry').first().getByRole('button',{name:'播放 新闻测试台',exact:true}).isDisabled());
    });
    await check('drag reorder and keyboard alternatives',async()=>{
      await page.locator('#stations .entry').first().dragTo(page.locator('#stations .entry').nth(1));
      assert.equal(await page.locator('#stations .entry-name').first().textContent(),'音乐广播');
      await page.locator('#stations .entry').first().getByRole('button',{name:'↓',exact:true}).press('Enter');
      assert.equal(await page.locator('#stations .entry-name').first().textContent(),'新闻测试台');
      await saveDraft();
    });
    await check('new station is a draft; reload cancel protects it',async()=>{
      await page.locator('#new').click();await page.locator('#name').fill('草稿测试台');
      await page.locator('#category').fill('自定义');await page.locator('#url').fill('https://example.com/draft.mp3');
      await page.locator('#note').fill('尚未保存的备注');await page.locator('#apply').click();
      assert.equal(await page.locator('#stations .entry').count(),3);assert.equal(stored.length,2);
      expectedDialogs.push(false);await page.locator('#reload').click();
      assert.equal(await page.locator('#stations .entry').count(),3);
      await saveDraft();
      assert.equal(stored.length,3);
    });
    await check('M3U file import appends deduplicated draft; explicit save persists',async()=>{
      const m3u='#EXTM3U\n#EXTINF:-1,已有台\nhttps://example.com/one.mp3\n#EXTINF:-1 group-title="导入分类",导入电台\nhttps://example.com/import.mp3\n';
      const before=saves.length;await page.locator('#import-open').click();
      await page.locator('#m3u-file').setInputFiles({name:'stations.m3u',mimeType:'text/plain',buffer:Buffer.from(m3u)});
      await page.waitForFunction(()=>document.getElementById('m3u').value.includes('#EXTM3U'));
      await page.locator('#import-confirm').click();
      assert.equal(await page.locator('#stations .entry').count(),4);assert.equal(saves.length,before);
      assert.equal(imports.length,0,'import API replaces data; UI draft import must not call it');
      await saveDraft();assert.equal(stored.length,4);
      assert.equal(stored.at(-1).name,'导入电台');assert.equal(stored.at(-1).category,'导入分类');
    });
    await check('CN search, disabled favorite during drafts, safe XSS text',async()=>{
      await page.locator('#stations .entry').first().getByRole('button',{name:'编辑',exact:true}).click();
      await page.locator('#note').fill('保留编辑中的备注');
      await page.locator('#query').fill('音乐');await page.locator('#search-submit').click();
      await page.getByRole('button',{name:'收藏并保存',exact:true}).waitFor();
      assert.equal(searches.at(-1).q,'音乐');assert((await page.locator('#results').innerText()).includes(evil));
      assert.equal(await page.locator('#results img').count(),0);assert.equal(await page.evaluate(()=>window.radioXss),undefined);
      assert(await page.getByRole('button',{name:'收藏并保存',exact:true}).isDisabled());
      assert.equal(await page.locator('#note').inputValue(),'保留编辑中的备注');
      await page.locator('#apply').click();assert(await page.getByRole('button',{name:'收藏并保存',exact:true}).isDisabled());
      await saveDraft();
      await page.getByRole('button',{name:'收藏并保存',exact:true}).click();
      await page.waitForFunction(()=>document.querySelectorAll('#stations .entry').length===5);
      assert.equal(stored.at(-1).id,'found');assert.equal(favorites.length,1,'favorites uses atomic endpoint');
      assert.equal(await page.locator('#stations img').count(),0);
      assert.equal(await page.evaluate(()=>window.radioXss),undefined);await noOverflow();
    });
    await check('WebSocket station/status update',async()=>{
      assert(socket);state={...state,station_name:'物理按键切台',title:'实时节目',state:3,version:99};socket.send(JSON.stringify(state));
      await page.locator('#live').filter({hasText:'物理按键切台'}).waitFor();
      await page.locator('#meta').filter({hasText:'实时节目'}).waitFor();await noOverflow();
      state={...state,muted:true,volume:96,version:100};socket.send(JSON.stringify(state));
      await page.waitForFunction(()=>document.getElementById('vol').textContent==='0 / 9');
      assert.equal(await page.locator('#volume').inputValue(),'0');
      state={...state,muted:false,volume:1,version:101};socket.send(JSON.stringify(state));
      await page.waitForFunction(()=>document.getElementById('vol').textContent==='1 / 9');
      assert.equal(await page.locator('#volume').inputValue(),'1');
    });
    await check('two editors: stale save gets 409 and preserves local draft',async()=>{
      const second=await context.newPage();await second.routeWebSocket('**/radio/ws',()=>{});
      await second.goto(url);await second.locator('#stations .entry').first().waitFor();
      await page.locator('#stations .entry').first().getByRole('button',{name:'编辑',exact:true}).click();
      await page.locator('#note').fill('第一个编辑器已保存');await page.locator('#apply').click();await saveDraft();
      await second.locator('#stations .entry').first().getByRole('button',{name:'编辑',exact:true}).click();
      await second.locator('#note').fill('第二个编辑器必须保留的草稿');await second.locator('#apply').click();
      const before=saves.length;await second.locator('#save').click();
      await second.locator('#error').filter({hasText:'其他页面已更新'}).waitFor();
      assert.equal(saves.length,before);assert.equal(stored[0].note,'第一个编辑器已保存');
      assert((await second.locator('#stations .entry-meta').first().textContent()).includes('第二个编辑器必须保留的草稿'));
      assert.equal(await second.locator('#save').isDisabled(),false);
      await second.close();
    });
    assert.deepEqual(expectedDialogs,[]);assert.deepEqual(errors,[]);
    await page.screenshot({path:path.join(artifacts,`${name}-verified.png`),fullPage:true});
    report.scenes.push({name,viewport,checks,consoleErrors:errors,horizontalOverflow:false});
    await context.close();
  }
  report.passed=true;
})().catch(error=>{report.passed=false;report.error=error.stack;process.exitCode=1;console.error(error);})
.finally(async()=>{report.finished=new Date().toISOString();fs.writeFileSync(path.join(artifacts,'report.json'),JSON.stringify(report,null,2));if(browser)await browser.close();await new Promise(resolve=>server.close(resolve));console.log(JSON.stringify(report,null,2));});
