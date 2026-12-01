// Isolated visual/native interaction regression; never connects to device services.
const {chromium}=require(process.env.PLAYWRIGHT_MODULE || 'playwright');
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
(async()=>{
 const root=path.resolve(__dirname,'../..');
 const html=fs.readFileSync(path.join(root,'previews/radio/index.html'),'utf8').replace(/<script src="[^"]+"><\/script>/g,'');
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'});
 try{
  const page=await browser.newPage({viewport:{width:1200,height:900}}),errors=[];
  page.on('pageerror',e=>errors.push(e.message));
  await page.setContent(html);await page.waitForTimeout(500);

  assert.equal(await page.locator('.screen').first().evaluate(el=>el.offsetWidth+'x'+el.offsetHeight),'400x300');
  assert.equal(await page.locator('.status').evaluate(el=>el.offsetHeight),32,'existing system status bar remains 32px');
  assert.equal(await page.locator('.player-pane').evaluate(el=>el.offsetWidth),238,'plan B left player is 238px');
  assert.equal(await page.locator('#station-sidebar').evaluate(el=>el.offsetWidth),162,'plan B right list is 162px');
  assert.equal(await page.locator('.station-logo').evaluate(el=>el.offsetWidth+'x'+el.offsetHeight),'52x52');
  assert.equal(await page.locator('#logo-name').innerText(),'上海');
  assert.equal(await page.locator('.station-summary .station-logo').evaluate(el=>getComputedStyle(el).rowGap),'5px');
  assert.equal(await page.locator('.station-summary .tag').evaluate(el=>getComputedStyle(el).fontSize),'14px');
  assert.equal(await page.locator('#station-name').evaluate(el=>getComputedStyle(el).textAlign),'left');
  assert.equal(await page.locator('#station-name').evaluate(el=>getComputedStyle(el).fontSize),'17px');
  assert.equal(await page.locator('#station-name').evaluate(el=>getComputedStyle(el).textOverflow),'clip');
  const planBVerticalOrder=await page.evaluate(()=>['.station-summary','#frequency','.spectrum-panel','.playback-row','.volume-row'].map(selector=>document.querySelector(selector).getBoundingClientRect().top));
  assert.deepEqual(planBVerticalOrder,[...planBVerticalOrder].sort((a,b)=>a-b),'plan B player content follows summary, subtitle, spectrum, playback, volume order');
  assert.equal(await page.locator('#programme-title').count(),0,'plan B uses one frequency/programme subtitle');
  assert.equal(await page.locator('#spectrum-bars .spectrum-bar').count(),12,'plan B uses 12 spectrum bars');
  assert.equal(await page.locator('#spectrum-bars .spectrum-peak').count(),12,'each spectrum bar has a peak line');
  assert.equal(await page.locator('#spectrum-bars svg, #volume-bars svg').count(),0,'plan B does not use sine or speaker SVGs');
  assert.equal(await page.locator('#volume-bars .vol-sq').count(),9);
  assert.equal(await page.locator('#volume-bars .vol-sq.filled').count(),5);
  assert.equal(await page.locator('#volume-bars .vol-sq').first().evaluate(el=>el.offsetWidth+'x'+el.offsetHeight),'7x7');
  assert.equal(await page.locator('#percent').innerText(),'5');

  assert.equal(await page.locator('#station-sidebar .row').count(),5);
  assert.equal(Math.abs((await page.locator('#station-sidebar .row').first().evaluate(el=>el.getBoundingClientRect().height))-47.6)<0.1,true);
  assert.equal(await page.locator('#station-sidebar .selected .num').innerText(),'03');
  assert.equal(await page.locator('#station-sidebar .selected').evaluate(el=>getComputedStyle(el).backgroundColor),'rgb(0, 0, 0)');
  assert.equal(await page.locator('#station-sidebar .selected .note').innerText(),'♪');
  assert.equal((await page.locator('.device-key-hints').innerText()).replace(/\s+/g,''),'KEY确认切台/播停BOOT向下选台长按返回');
  assert.equal(await page.locator('.device-key-hints span').nth(1).evaluate(el=>getComputedStyle(el,'::before').content),'"|"');
  assert.equal(await page.locator('.device-key-hints').evaluate(el=>getComputedStyle(el).fontSize),'11px');
  assert.equal(await page.locator('.device-key-hints').evaluate(el=>getComputedStyle(el).fontWeight),'400','bottom hint uses regular weight');
  assert.deepEqual(await page.locator('.device-key-hints kbd').evaluateAll(elements=>elements.map(el=>[getComputedStyle(el,'::before').content,getComputedStyle(el,'::after').content])),[['"["','"]"'],['"["','"]"']],'KEY and BOOT display in brackets');
  assert.equal(await page.locator('.device-key-hints span').nth(1).evaluate(el=>getComputedStyle(el).gap),'4px','bottom hint adds space after key labels');

  await page.evaluate(()=>{setSleep(30);render();});
  const sleepPosition=await page.evaluate(()=>{const frequency=document.querySelector('#frequency').getBoundingClientRect(),sleep=document.querySelector('#sleep').getBoundingClientRect(),spectrum=document.querySelector('.spectrum-panel').getBoundingClientRect(),player=document.querySelector('.player-pane').getBoundingClientRect();return {frequencyBottom:frequency.bottom,sleepTop:sleep.top,sleepBottom:sleep.bottom,spectrumTop:spectrum.top,playerLeft:player.left,playerRight:player.right,sleepLeft:sleep.left,sleepRight:sleep.right};});
  assert.ok(sleepPosition.sleepTop>=sleepPosition.frequencyBottom,'sleep timer starts below the programme line');
  assert.ok(sleepPosition.sleepBottom<=sleepPosition.spectrumTop,'sleep timer does not overlap the spectrum');
  assert.ok(sleepPosition.sleepLeft>=sleepPosition.playerLeft&&sleepPosition.sleepRight<=sleepPosition.playerRight,'sleep timer stays inside the left player pane');
  fs.mkdirSync(path.join(root,'artifacts'),{recursive:true});
  await page.screenshot({path:path.join(root,'artifacts/radio-plan-b-sleep-preview.png'),fullPage:true});
  await page.evaluate(()=>{setSleep(0);render();});

  await page.keyboard.press('ArrowRight');
  assert.equal(await page.evaluate(()=>state.station),2);
  assert.equal(await page.evaluate(()=>state.cursor),3);
  assert.equal(await page.evaluate(()=>state.playing),true);
  assert.equal(await page.locator('#station-sidebar .selected .num').innerText(),'04');
  assert.equal(await page.locator('#station-sidebar .selected .note').innerText(),'');
  fs.mkdirSync(path.join(root,'artifacts'),{recursive:true});
  await page.screenshot({path:path.join(root,'artifacts/radio-plan-b-selection-preview.png'),fullPage:true});

  await page.keyboard.press('Enter');
  assert.equal(await page.evaluate(()=>state.station),3);
  assert.equal(await page.evaluate(()=>state.playing),true);
  assert.equal(await page.locator('#station-sidebar .selected .note').innerText(),'♪');

  await page.keyboard.press('Enter');
  assert.equal(await page.evaluate(()=>state.playing),false);
  assert.match(await page.locator('#playback').innerText(),/^⏸ /);
  assert.equal(await page.locator('#spectrum-bars').evaluate(el=>el.classList.contains('inactive')),true);
  assert.equal(await page.locator('#paused-line').evaluate(el=>el.classList.contains('active')),true);
  assert.equal(await page.locator('#station-sidebar .selected .note').innerText(),'♪','current channel marker persists while paused');

  await page.evaluate(()=>{state.volumeStep=0;render();});
  assert.equal(await page.locator('#volume-bars .vol-sq.filled').count(),0);
  assert.equal(await page.locator('#paused-line').evaluate(el=>el.classList.contains('active')),true,'mute uses the plan B paused baseline');
  for(const [step,filled] of [[0,0],[1,1],[5,5],[9,9]]){
   await page.evaluate(step=>{state.volumeStep=step;render();},step);
   assert.equal(await page.locator('#volume-bars .vol-sq.filled').count(),filled);
   assert.equal(await page.locator('#percent').innerText(),String(step));
  }
  await page.evaluate(()=>{state.volumeStep=5;state.station=state.cursor=2;render();});

  await page.evaluate(()=>{stations[2][0]='很长很长的中文电台名称与节目频道测试';state.updated=1;render();});
  assert.equal(await page.locator('#station-name').evaluate(el=>el.scrollWidth>el.clientWidth),true);
  assert.equal(await page.locator('#frequency').evaluate(el=>el.scrollWidth>el.clientWidth),true);
  fs.mkdirSync(path.join(root,'artifacts'),{recursive:true});
  await page.screenshot({path:path.join(root,'artifacts/radio-plan-b-paused-preview.png'),fullPage:true});
  await page.evaluate(()=>{stations[2][0]='上海动感 101';state.updated=0;state.playing=true;render();});

  await page.evaluate(()=>{state.station=state.cursor=17;state.listTop=13;render();});
  assert.equal(await page.locator('#station-sidebar .selected .num').innerText(),'18');
  await page.keyboard.press('ArrowRight');
  assert.equal(await page.evaluate(()=>state.cursor),0);
  assert.equal(await page.evaluate(()=>state.listTop),0);
  assert.equal(await page.evaluate(()=>state.station),17);
  assert.equal(await page.locator('#station-sidebar .selected .num').innerText(),'01');
  await page.keyboard.press('Enter');
  assert.equal(await page.evaluate(()=>state.station),0);
  assert.equal(await page.evaluate(()=>state.playing),true);

  await page.keyboard.press('Escape');
  assert.deepEqual(await page.locator('#menu .menu-row').allTextContents(),['后台播放','电台列表','音量：5 档','停止并退出','电台管理','定时退出']);
  await page.keyboard.press('Escape');
  assert.equal(await page.locator('#menu').isVisible(),false);
  await page.evaluate(()=>{state.station=state.cursor=2;state.listTop=0;state.playing=true;state.volumeStep=5;render();});
  await page.waitForTimeout(400);
  fs.mkdirSync(path.join(root,'artifacts'),{recursive:true});
  await page.screenshot({path:path.join(root,'artifacts/radio-plan-b-preview.png'),fullPage:true});

  await page.evaluate(()=>{stations[2][0]='很长很长的中文电台名称与节目频道测试';render();tickMarquees(Date.now()+1300);});
  assert.ok(await page.locator('#station-name').innerText()!== '很长很长的中文电台名称与节目频道测试','long names advance');
  await page.evaluate(()=>{openMenu();state.menuCursor=5;confirm();});
  assert.match(await page.locator('#menu h2').innerText(),/定时退出/);
  await page.keyboard.press('ArrowRight');await page.keyboard.press('Enter');
  assert.ok(await page.evaluate(()=>state.sleepDeadline>Date.now()),'menu starts timer');
  await page.evaluate(()=>{openMenu();state.menuCursor=0;confirm();});
  assert.equal(await page.evaluate(()=>state.exited&&state.sleepDeadline>0),true,'background retains timer');
  await page.evaluate(()=>tickSleep(state.sleepDeadline));
  assert.equal(await page.evaluate(()=>!state.playing&&state.exited&&!state.sleepDeadline),true,'background expiry stops');
  await page.evaluate(()=>{state.exited=false;state.playing=true;setSleep(120);openMenu();state.menuCursor=3;confirm();});
  assert.equal(await page.evaluate(()=>state.sleepDeadline),0,'early stop cancels timer');
  await page.evaluate(()=>{state.exited=false;state.playing=true;setSleep(15);openMenu();state.menuCursor=5;confirm();state.sleepCursor=0;confirm();});
  assert.equal(await page.evaluate(()=>state.sleepDeadline),0,'disable timer');
  await page.evaluate(()=>{state.station=state.cursor=2;stations[2][0]='上海动感 101';render();});
  await page.setViewportSize({width:320,height:900});await page.waitForTimeout(100);
  assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=window.innerWidth),true,'320px layout does not overflow horizontally');
  assert.deepEqual(errors,[]);
  console.log('native preview: plan B split layout, 12-bar spectrum, 9-square volume, BOOT selection and KEY confirmation PASS');
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
