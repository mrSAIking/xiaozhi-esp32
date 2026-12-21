// Browser-level smoke test and reproducible screenshots using a local Chromium installation.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createServer } from "node:http";
import { mkdir, mkdtemp, readFile, writeFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { setTimeout as pause } from "node:timers/promises";
const web = "main/boards/anime-companion-s3/web/",
  vendor = "components/78__esp-wifi-connect/assets/";
const previewOutput=process.env.AURA_PREVIEWS || "previews/aura-dashboard";
await mkdir(previewOutput,{recursive:true});
const orbDefaults={density:6,rotation:5,glow:6,breathing:5,response:6,size:9,quality:1,pulse:true,rings:true};
const auraDefaults={breath_on:true,hand_on:true,breath_ds:45,breath_pct:50,hand_ds:60,hand_pct:30,hair_on:true,hair_ds:60,hair_pct:25,dress_on:true,dress_ds:55,dress_pct:20};
const auronDefaults={breath_on:true,hand_on:true,breath_ds:46,breath_pct:58,hand_ds:68,hand_pct:36,hair_on:true,hair_ds:57,hair_pct:40};
const motion={aura:{...auraDefaults},auron:{...auronDefaults}};
const snapshot = {
  orb:{...orbDefaults},
  calendar:{enabled:true,sync:true,night:false,h24:false,showing:false},
  saver:{enabled:true,style:0,jpeg:48,active:"ai",
    image:{capacity:94208,bytes:0,revision:0}},
  timer:{status:"inactive",running:false,duration_seconds:0,remaining_seconds:0,alarm_seconds:10,animate:true},
  voice:{engine:"Official WakeNet9",phrase:"Hey Kira",native_threshold:0,wake:true,single:false,ack:true,interrupt:true},
  music:{enabled:true,station_ready:false,fetching:false,verified:false,url:"https://raw.githubusercontent.com/mrSAIking/aura-music/main/songs.json",library:"Awaiting home Wi-Fi"},
  animation:{...auraDefaults},animation_saved:true,
  internal_free:201240,psram_free:6870280,build:"8c27f1ba3dca",
  character:"aura", home: false, white:false, half:false, subtitles:false, volume:65,
  enabled: false,
  city: "",
  country: "",
  units: "metric",
  zone: "Asia/Kolkata",
  automatic: true,
  h24: false,
  device_state:"Wi-Fi setup",cloud:"Connected",ssid:"Studio",rssi:-52,saved_networks:["Studio"],
  last_update:0,
  firmware: "2.6.0", board:"anime-companion-s3",
  ip: "192.168.4.1",
  clock: { synchronized: false },
  cities: [],
  tavily:{enabled:true,key_saved:false,status:"API key required",last_success:0},station_connected:false,
  weather_status: "Disabled",
};
let home = false, persisted={aura:{...auraDefaults},auron:{...auronDefaults}}, saves=0;
let joinResult="failure", submissions=0, delayed=false, cityResponse=200, catalogOK=true;
let exitCalls=0, rejectAdvanced=true;
const deviceSettings={group0:false,group1:false};
let tavilyToken="", weatherToken="";
const providerSaves=[];
function keyStatus(on, token) {
  if (!on) return "Disabled";
  if (!token) return "API key required";
  if (!snapshot.station_connected) return "Awaiting Wi-Fi";
  return token.includes("invalid") || token==="c".repeat(32)?"Invalid API key":"Connected";
}
const results=[{name:"London",state:"England",country:"GB",lat:51.5073,lon:-0.1276},
  {name:"London",state:"Ontario",country:"CA",lat:42.9849,lon:-81.2453}];
let uploaded=null;
let rejectMedia=false;
const server = createServer(async (req, res) => {
  const route = new URL(req.url, "http://localhost").pathname;
  if (route === "/aura-media") {
    const query=new URL(req.url,"http://localhost").searchParams, slot=snapshot.saver.image;
    if(query.get("kind")!=="image"){res.writeHead(404);return res.end();}
    if(req.method==="POST") {
      assert.equal(req.headers["x-aura-request"],"1");
      assert.equal(req.headers["content-type"],"application/octet-stream");
      const chunks=[];
      for await(const part of req)chunks.push(part);
      const encoded=Buffer.concat(chunks);
      const {crc32}=await import("node:zlib");
      assert.equal(req.headers["x-aura-crc32"],crc32(encoded).toString(16).padStart(8,"0"));
      assert.equal(encoded.readUInt32LE(0),0x314d5541);
      assert.ok(encoded.length<=slot.capacity);
      const [w,h,fps,count]=[4,6,8,10].map(i=>encoded.readUInt16LE(i));
      const duration=encoded.readUInt32LE(12);
      assert.deepEqual([w,h,fps,count,duration],[320,480,0,1,0]);
      const first=encoded.subarray(20);
      assert.equal(first.length,encoded.readUInt32LE(16));
      assert.equal(first.readUInt16BE(0),0xffd8);
      assert.equal(first.readUInt16BE(first.length-2),0xffd9);
      if(rejectMedia) {res.writeHead(503,{"Content-Type":"text/plain"});return res.end("Upload interrupted");}
      Object.assign(slot,{bytes:encoded.length,revision:slot.revision+1});
      uploaded={encoded,first};
      await writeFile(path.join(previewOutput,"saver-image-encoded.aura"),encoded);
      res.writeHead(200,{"Content-Type":"application/json"});return res.end("{}");
    }
    if(req.method==="DELETE") {
      assert.equal(req.headers["x-aura-request"],"1");
      uploaded=null;slot.bytes=0;++slot.revision;
      if(snapshot.saver.active==="image")snapshot.saver.active="calendar";
      res.writeHead(200,{"Content-Type":"application/json"});return res.end("{}");
    }
    const media=uploaded;
    if(!media){res.writeHead(404);return res.end();}
    const thumbnail=query.has("preview");
    res.writeHead(200,{"Content-Type":thumbnail?"image/jpeg":"application/octet-stream"});
    return res.end(thumbnail?media.first:media.encoded);
  }
  if (route === "/api/aura") {
    if(delayed && req.method==="GET") await pause(200);
    assert.equal(req.headers.authorization, undefined);
    if (req.method === "POST") {
      assert.equal(req.headers["x-aura-request"], "1");
      let raw = "";
      for await (const part of req) raw += part;
      const p = JSON.parse(raw);
      if(p.action.startsWith("music_")){
        assert.ok(["music_save","music_refresh"].includes(p.action));
        if(p.action==="music_save"){
          Object.assign(snapshot.music,{enabled:p.enabled,url:p.url,verified:false,library:"Refresh queued"});
        } else {
          assert.equal(snapshot.music.station_ready,true);
          snapshot.music.verified=catalogOK;
          snapshot.music.library=catalogOK?"Verified":"Invalid catalog or song path";
        }
      }
      if (p.action === "appearance" || p.action==="volume") Object.assign(snapshot,p);
      if (p.action==="timer_start") {
        assert.equal(p.duration_seconds,90);
        Object.assign(snapshot.timer,{status:"running",running:true,duration_seconds:90,remaining_seconds:90});
      }
      if (p.action==="timer_cancel")
        Object.assign(snapshot.timer,{status:"cancelled",running:false,duration_seconds:0,remaining_seconds:0});
      if (p.action==="timer_preferences")
        Object.assign(snapshot.timer,{alarm_seconds:p.alarm_seconds,animate:p.animate});
      if(p.action==="saver"){
        const {action,...settings}=p;
        Object.assign(snapshot.saver,settings);
        if(!settings.enabled)snapshot.saver.active="ai";
      }
      if(p.action==="saver_show"){
        assert.equal(snapshot.saver.enabled,true);
        snapshot.saver.active=snapshot.saver.style===2 && uploaded?"image":"calendar";
      }
      if (p.action === "calendar") {
        const {enabled,sync,night,h24}=p;
        assert.ok([enabled,sync,night,h24].every(x=>typeof x==="boolean"));
        snapshot.calendar={enabled,sync,night,h24,showing:enabled&&snapshot.calendar.showing};
      }
      if(p.action==="orb"){
        const {action,defaults,...settings}=p;
        snapshot.orb=defaults ? {...orbDefaults} : settings;
      }
      if(["animation","preview_animation"].includes(p.action)){
        const {action,animation_view,...settings}=p;
        assert.ok(animation_view==="aura" || animation_view==="auron");
        motion[animation_view]=settings;
        if(action==="animation"){persisted[animation_view]={...settings};saves++;}
      }
      if (p.action === "tavily"){
        snapshot.tavily.enabled=p.enabled;
        providerSaves.push(p);
        if(p.clear_key) tavilyToken="";
        else if(p.key) tavilyToken=p.key;
      }

      if(p.action==="time"){
        Object.assign(snapshot,{zone:p.zone,h24:p.h24,automatic:p.automatic});
        const minutes=({"Europe/London":60,"Asia/Kolkata":330,"Asia/Kathmandu":345,"America/St_Johns":-150})[p.zone];
        const absolute=Math.abs(minutes);
        snapshot.clock={synchronized:true,epoch:1719835200,last_sync:1719835200,offset_minutes:minutes,
          offset:"UTC"+(minutes<0?"-":"+")+String(Math.floor(absolute/60)).padStart(2,"0")+":"+String(absolute%60).padStart(2,"0")};
      }
      if(p.action==="search"){
        assert.ok(snapshot.station_connected);
        assert.equal(p.city,"London");
        assert.equal(p.key,"a".repeat(32));
        snapshot.city_lookup={id:p.lookup_id,status:cityResponse===200?"City search complete":"OpenWeather HTTP 401: invalid key or activation pending",
          results:cityResponse===200?results:[]};
      }
      if(p.action==="weather"){
        const {action,key,clear_key,...preferences}=p;
        Object.assign(snapshot,preferences);
        providerSaves.push(p);
        if(clear_key) weatherToken="";
        else if(key) weatherToken=key;
        delete snapshot.city_lookup;
        if (p.enabled && Number.isFinite(p.lat))
          snapshot.weather={location:p.city,description:"scattered clouds",temp:19.7,temp_min:18,temp_max:21,
            feels_like:19,humidity:65,wind_speed:3,wind_unit:"m/s",sunrise:1719805930,sunset:1719865100,
            observed_at:1719835200,temperature_unit:"C"};
        snapshot.last_update=snapshot.weather?1719835200:0;
      }
    }
    res.setHeader("content-type", "application/json");
    const visual=snapshot.character==="auron" ? "auron" : "aura";
    snapshot.animation=motion[visual];
    snapshot.animation_saved=JSON.stringify(motion[visual])===JSON.stringify(persisted[visual]);
    snapshot.key_saved=Boolean(weatherToken);
    snapshot.tavily.key_saved=Boolean(tavilyToken);
    snapshot.weather_status=keyStatus(snapshot.enabled,weatherToken);
    snapshot.tavily.status=keyStatus(snapshot.tavily.enabled,tavilyToken);
    res.end(JSON.stringify({ ...snapshot, home }));
    return;
  }
  if (route === "/submit") {
    assert.equal(req.headers["x-aura-request"], "1");
    submissions++;
    for await (const chunk of req) { /* consume test form */ }
    await pause(120);
    if (joinResult === "timeout") await pause(900);
    if (joinResult === "lost") {
      res.writeHead(200,{"content-type":"application/json","content-length":"80"});
      res.write("{"); await pause(40); req.socket.destroy(); return;
    }
    res.setHeader("content-type","application/json");
    res.end(JSON.stringify(joinResult === "success" ? {success:true,ip:"192.168.1.42"} :
      {success:false,error:"Authentication failed. Check the password."}));
    return;
  }
  if (route==="/advanced/submit") {
    assert.equal(req.headers["x-aura-request"],"1");
    let raw="";
    for await (const part of req) raw+=part;
    const payload=JSON.parse(raw);
    res.setHeader("content-type","application/json");
    if (rejectAdvanced) {
      res.writeHead(400);
      res.end(JSON.stringify({error:"Invalid device setting",field:"enabled"}));
    } else {
      deviceSettings[payload.id]=payload.values.enabled;
      res.end(JSON.stringify({success:true}));
    }
    return;
  }
  if (route==="/exit") {
    assert.equal(req.headers["x-aura-request"],"1");
    exitCalls++;
    res.setHeader("content-type","application/json");
    res.end(JSON.stringify({success:true}));
    return;
  }
  const files = {
    "/": [web + "portal.html", "text/html"],
    "/done.html": [web + "portal.html", "text/html"],
    "/project-aura-logo.png": [web + "project-aura-logo.png", "image/png"],
    "/aura-auron.webp": [web + "aura_auron.webp", "image/webp"],
    "/aura-purple.webp": [web + "aura_purple.webp", "image/webp"],
    "/aura-orb.webp": [web + "aura_orb.webp", "image/webp"],
    "/calendar-day.png": [web + "calendar-day.png", "image/png"],
    "/calendar-night.png": [web + "calendar-night.png", "image/png"],
    "/aura-zones.json": [web + "aura_zones.json.gz", "application/json"],
    "/network": [vendor + "wifi_configuration.html", "text/html"],
    "/advanced.js": [vendor + "wifi_config_group.js", "text/javascript"],
  };
  if (files[route]) {
    res.setHeader("content-type", files[route][1]);
    if (route==="/aura-zones.json") res.setHeader("content-encoding","gzip");
    res.end(await readFile(files[route][0]));
    return;
  }
  res.setHeader("content-type", "application/json");
  const fixtures={
    "/scan":{aps:[{ssid:"Studio",rssi:-52,authmode:3},{ssid:"Guest",rssi:-67,authmode:3}]},
    "/saved/list":["Studio"],
    "/advanced/config":["Project Aura · OTA","Sleep Mode"].map((title,i)=>({
      id:"group"+i,title,fields:[{id:"enabled",label:"Enable",type:"boolean"}],values:{enabled:deviceSettings["group"+i]}})),
  };
  res.end(JSON.stringify(fixtures[route] || []));
});
await new Promise((ok) => server.listen(0, "127.0.0.1", ok));
const profile = await mkdtemp(path.join(tmpdir(), "aura-browser-"));
const child = spawn(
  process.env.BROWSER || "chromium",
  [
    "--headless",
    "--proxy-server=http://127.0.0.1:" + server.address().port,
    "--disable-gpu",
    "--disable-background-networking",
    "--no-first-run",
    "--remote-debugging-pipe",
    "--user-data-dir=" + profile,
  ],
  { windowsHide: true, stdio: ["ignore", "ignore", "ignore", "pipe", "pipe"] },
);
let seq = 0,
  buf = "",
  sessionId;
const requests = new Map();
const dialogs = [];
child.stdio[4].setEncoding("utf8");
child.stdio[4].on("data", (chunk) => {
  buf += chunk;
  let i;
  while ((i = buf.indexOf("\0")) >= 0) {
    const m = JSON.parse(buf.slice(0, i));
    buf = buf.slice(i + 1);
    if (m.method==="Page.javascriptDialogOpening") dialogs.push(m.params);
    if (requests.has(m.id)) {
      requests.get(m.id)(m);
      requests.delete(m.id);
    }
  }
});
async function call(method, params = {}, session = sessionId) {
  const id = ++seq;
  const result = new Promise((ok) => requests.set(id, ok));
  child.stdio[3].write(
    JSON.stringify({ id, method, params, sessionId: session }) + "\0",
  );
  const m = await result;
  if (m.error) throw Error(m.error.message);
  return m.result;
}
async function evaluate(expression) {
  const r = await call("Runtime.evaluate", {
    expression,
    awaitPromise: true,
    returnByValue: true,
  });
  if (r.exceptionDetails) throw Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
  return r.result.value;
}
async function until(expr) {
  for (let n = 0; n < 80; n++) {
    if (await evaluate(expr)) return;
    await pause(50);
  }
  throw Error(expr);
}
async function click(id) {
  const point=await evaluate('(()=>{const element=document.getElementById('+JSON.stringify(id)+');element.scrollIntoView({block:"center"}); const rect=element.getBoundingClientRect();return {x:rect.x+rect.width/2,y:rect.y+rect.height/2};})()');
  assert.ok(point.x>0 && point.y>0,id+" must be visible before clicking");
  await call("Input.dispatchMouseEvent",{type:"mousePressed",button:"left",clickCount:1,...point});
  await call("Input.dispatchMouseEvent",{type:"mouseReleased",button:"left",clickCount:1,...point});
}
async function enterText(id,text) {
  await click(id);
  await call("Input.insertText",{text});
}
async function confirmClear(id,accept) {
  const action=click(id);
  const limit=Date.now()+4000;
  while(!dialogs.length && Date.now()<limit) await pause(25);
  const dialog=dialogs.shift();
  assert.equal(dialog?.type,"confirm");
  assert.match(dialog.message,/Clear the saved .* API key/);
  await call("Page.handleJavaScriptDialog",{accept});
  await action;
}
async function passwordPromptEvents() {
  const groups=await Promise.all(["PasswordBubble.DisplayDisposition","PasswordGeneration",
    "PasswordManager.SaveUIDismissalReason","PasswordManager.UpdateUIDismissalReason"].map(query=>
    call("Browser.getHistograms",{query})));
  return groups.flatMap(group=>group.histograms.map(({name,count})=>({name,count})))
    .sort((a,b)=>a.name.localeCompare(b.name));
}
try {
  const { targetId } = await call("Target.createTarget", {
    url: "about:blank",
  });
  ({ sessionId } = await call("Target.attachToTarget", {
    targetId,
    flatten: true,
  }));
  await call("Page.enable");
  async function openDashboard(host) {
    await call("Page.navigate", {url:"http://" + host + "/"});
    await until("typeof state !== 'undefined' && state && section === 'overview' && !$('overview').hidden");
    assert.equal(await evaluate("location.hostname"), host);
    assert.equal(await evaluate("document.querySelector('#setupCode,#login,#unlock,#access')"), null);
  }

  const modes=[["desktop",1360,960],["mobile",412,915]];
  const pages=["overview","appearance","animation","music","voice","wifi","webSearch","weather","timer","calendar","time","advanced"];
  async function dimensions(device,width,height) {
    await call("Emulation.setDeviceMetricsOverride",{width,height,deviceScaleFactor:1,mobile:device==="mobile"});
  }
  async function screenshot(name,width,height) {
    await pause(160);
    assert.equal(await evaluate("document.documentElement.scrollWidth<=innerWidth"),true,name);
    const metrics=await call("Page.getLayoutMetrics");
    const shot=await call("Page.captureScreenshot",{format:"png",captureBeyondViewport:true,
      clip:{x:0,y:0,width,height:Math.max(height,metrics.cssContentSize.height),scale:1}});
    await writeFile(path.join(previewOutput,name+".png"),Buffer.from(shot.data,"base64"));
  }
  let uncaught=[];
  child.stdio[4].on("data", chunk=>{
    if (chunk.includes('"method":"Runtime.exceptionThrown"')) uncaught.push(chunk.slice(0,400));
  });
  await call("Runtime.enable");
  for (const [device,width,height] of modes) {
    await dimensions(device,width,height);
    await openDashboard("192.168.4.1");
    assert.deepEqual(await evaluate("[...document.querySelectorAll('[data-page]')].map(b=>b.dataset.page)"),pages);
    assert.equal(await evaluate("document.querySelector('#audio,#services,#volume,#musicVolume,#mute,#testSearch,#musicTest,#test,#halfView,#songList,#songProgress,#musicStop,#lat,#lon')"),null);
    assert.equal(await evaluate("$('connection').textContent"),"Connected");
    for (const id of pages) {
      await evaluate("page("+JSON.stringify(id)+");window.scrollTo(0,0)");
      if (id==="wifi") await until("$('legacy').contentDocument?.getElementById('ssid')!=null");
      if (id==="advanced") {
        await until("$('deviceSettingsFrame').contentWindow?.auraSaveDeviceSettings");
        assert.deepEqual(await evaluate("[...document.querySelectorAll('[aria-current=page]')].map(b=>b.dataset.page)"),["advanced"]);
      }
      if (id==="overview") await until("$('heroImage').naturalWidth>0");
      if (id==="appearance") await until("[...$('appearance').querySelectorAll('img')].every(i=>i.naturalWidth>0)");
      await screenshot(device+"-"+id,width,height);
    }
    await evaluate("page('weather');$('countryPicker').open=true");
    await until("$('countryOptions').children.length===250");
    await screenshot(device+"-countries",width,height);
    await evaluate("$('countryPicker').open=false;page('time');$('zonePicker').open=true");
    await until("$('zoneOptions').children.length>500");
    await screenshot(device+"-timezones",width,height);
    await evaluate("$('zonePicker').open=false");
  }
  await evaluate("page('timer');$('timerMinutes').value='1';$('timerSeconds').value='30'");
  await click("timerStart");
  await until("state.timer.running && $('timerRemaining').textContent==='00:01:30'");
  await click("timerCancel");
  await until("state.timer.status==='cancelled' && $('timerRemaining').textContent==='00:00:00'");
  await evaluate("$('timerAlarm').value='8';$('timerAlarm').oninput();$('timerAnimate').click()");
  await click("timerSavePrefs");
  await until("state.timer.alarm_seconds===8 && !state.timer.animate");
  await openDashboard("192.168.4.1");
  await evaluate("page('timer')");
  assert.equal(await evaluate("$('timerAlarm').value==='8' && !$('timerAnimate').checked"),true);
  const oldClock=snapshot.clock;
  async function assertTftMatch(sample) {
    if (!process.env.AURA_TFT_PREVIEWS) return;
    const reference=await readFile(path.join(process.env.AURA_TFT_PREVIEWS,"calendar-"+sample+"-preview.png"));
    const differences=await evaluate("(async()=>{"+
      "const img=new Image(); img.src='data:image/png;base64,"+reference.toString("base64")+"'; await img.decode();"+
      "const target=document.createElement('canvas');target.width=320;target.height=480;"+
      "const ctx=target.getContext('2d');ctx.drawImage(img,0,0);"+
      "const expected=ctx.getImageData(0,0,320,480).data;"+
      "const actual=$('calendarPreview').getContext('2d').getImageData(0,0,320,480).data;"+
      "return expected.reduce((count,value,i)=>count+(value!==actual[i]),0);})()");
    assert.equal(differences,0,"Dashboard canvas must match TFT "+sample+" pixels");
  }
  function fixtureTime(month,day,hour) {
    const epoch=Date.UTC(2026,month-1,day,hour,24)/1000-330*60;
    snapshot.clock={synchronized:true,epoch,offset_minutes:330,offset:"UTC+05:30",
      time:hour===22?"10:24:00 PM":"10:24:00 AM",date:["2026",String(month).padStart(2,"0"),day].join("-"),last_sync:epoch};
  }
  for (const [sample,month,day,hour] of [["six-rows",11,30,10],["day",10,21,10],["night",10,21,22]]) {
    fixtureTime(month,day,hour);
    for (const [device,width,height] of (sample==="six-rows"?modes.slice(0,1):modes)) {
      await dimensions(device,width,height);
      await openDashboard("192.168.4.1");
      await evaluate("page('calendar')");
      await until("calendarDrawn.has($('calendarPreview')) && $('calendarStatus').textContent.includes('Following')");
      assert.match(await evaluate("$('calendarCaption').textContent"),sample==="night"?/Night Mode/:/Day Mode/);
      assert.equal(await evaluate("calendarNight({sync:true},new Date('2026-12-07T18:00Z'))"),true);
      assert.equal(await evaluate("$('calendarNight').disabled"),true);
      assert.equal(await evaluate("$('calendar').querySelector('form,input[type=password]')"),null);
      await assertTftMatch(sample);
      if (sample!=="six-rows") await screenshot(device+"-calendar-"+sample,width,height);
    }
  }
  await click("calendarSync");
  await click("calendarNight");
  await evaluate("$('calendarFormat').value='24';$('calendarFormat').dispatchEvent(new Event('change'))");
  await click("calendarSave");
  await until("!state.calendar.sync && state.calendar.night && state.calendar.h24");
  await openDashboard("192.168.4.1");
  await evaluate("page('calendar')");
  await until("$('calendarFormat').value==='24' && $('calendarCaption').textContent.includes('Night Mode')");
  snapshot.saver.active="calendar";
  await click("saverEnabled");
  await click("saverSave");
  await until("!state.saver.enabled && state.saver.active==='ai'");
  assert.equal(snapshot.calendar.enabled,true);
  await click("saverEnabled");
  await click("saverSave");
  await until("state.saver.enabled");
  await dimensions(...modes[0]);
  const captureSaver=async name=>{
    for(const [device,width,height] of modes){
      await dimensions(device,width,height);
      await screenshot(device+"-saver-"+name,width,height);
    }
    await dimensions(...modes[0]);
  };
  assert.deepEqual(await evaluate("[...document.querySelectorAll('[data-saver] strong')].map(e=>e.textContent)"),
    ["Calendar Showcase","Custom Image"]);
  assert.equal(await evaluate("document.querySelector('#saverTrim,#saverFps,#saverPlay')"),null);
  await captureSaver("main");
  await evaluate("document.querySelector('[data-saver=\"2\"]').click()");
  const addImage="async (bad=false) => {"+
    "const art=document.createElement('canvas');art.width=480;art.height=300;const ctx=art.getContext('2d');"+
    "const g=ctx.createLinearGradient(0,0,480,300);g.addColorStop(0,'#72d2fa');g.addColorStop(1,'#593392');"+
    "ctx.fillStyle=g;ctx.fillRect(0,0,480,300);ctx.fillStyle='#fff1bc';ctx.beginPath();ctx.arc(240,115,63,0,2*Math.PI);ctx.fill();"+
    "for(let i=0;i<4;i++){ctx.fillStyle=['#464a93','#343974','#222a56','#171a38'][i];ctx.beginPath();ctx.moveTo(0,300);"+
    "ctx.lineTo(155,140+i*30);ctx.lineTo(240,220+i*18);ctx.lineTo(335,137+i*38);ctx.lineTo(480,298);ctx.fill();}"+
    "const dt=new DataTransfer();const png=await new Promise(r=>art.toBlob(r,'image/png'));"+
    "dt.items.add(bad?new File(['invalid'],'sample.txt',{type:'text/plain'}):new File([png],'twilight.png',{type:'image/png'}));"+
    "$('saverFile').files=dt.files;$('saverFile').dispatchEvent(new Event('change'));}";
  await evaluate("("+addImage+")(true)");
  await until("saverSource===null && $('saverCanvas').hidden");
  await evaluate("("+addImage+")()");
  await until("saverSource && !$('saverCanvas').hidden && $('saverEstimate').textContent.includes('320 × 480')");
  assert.equal(await evaluate("saverCrop.width/saverCrop.height"),2/3);
  assert.deepEqual(await evaluate("saverCropGeometry(480,300,0,true,1,0,0)"),{factor:320/480,x:0,y:0});
  assert.deepEqual(await evaluate("saverCropGeometry(480,300,90,false,1,999,999)"),{factor:320/300,x:0,y:16});
  await evaluate("$('saverFit').value='fit';$('saverFit').oninput()");
  assert.deepEqual(await evaluate("[...saverCrop.getContext('2d').getImageData(0,0,1,1).data]"),[0,0,0,255]);
  await evaluate("$('saverFit').value='fill';$('saverFit').oninput()");
  await captureSaver("image");
  rejectMedia=true;
  await click("saverUpload");
  await until("$('saverProgressText').textContent.includes('Upload interrupted')");
  assert.equal(uploaded,null);
  rejectMedia=false;
  await click("saverUpload");
  await until("state.saver.image.bytes && state.saver.active==='image' && !saverBusy");
  const backup=await evaluate("fetch(saverRoute()).then(r=>r.arrayBuffer()).then(b=>b.byteLength)");
  assert.equal(backup,uploaded.encoded.length);
  assert.equal(await evaluate("fetch('/aura-media?kind=video').then(r=>r.status)"),404);
  await openDashboard("project-aura.local");
  await evaluate("page('calendar')");
  await until("saverStyle===2 && $('saverStored').complete && $('saverStored').naturalWidth===320");

  const backupBytes=[...uploaded.encoded];
  await evaluate("(()=>{const dt=new DataTransfer();const bad=Uint8Array.from("+
    JSON.stringify(backupBytes)+");bad.fill(0,20);dt.items.add(new File([bad],'corrupt.aura'));"+
    "$('saverBackup').files=dt.files;$('saverBackup').dispatchEvent(new Event('change'));})()");
  await until("$('saverProgressText').textContent.includes('Could not decode the Aura image backup') && !saverBusy");
  assert.deepEqual([...uploaded.encoded],backupBytes);

  rejectMedia=true;
  await evaluate("(()=>{const dt=new DataTransfer();dt.items.add(new File([Uint8Array.from("+
    JSON.stringify(backupBytes)+")],'wallpaper.aura'));"+
    "$('saverBackup').files=dt.files;$('saverBackup').dispatchEvent(new Event('change'));})()");
  await until("$('saverProgressText').textContent.includes('Upload interrupted') && !saverBusy");
  assert.deepEqual([...uploaded.encoded],backupBytes);
  rejectMedia=false;
  await evaluate("window.confirm=()=>true");
  await click("saverDelete");
  await until("!state.saver.image.bytes && state.saver.active==='calendar'");
  assert.equal(uploaded,null);
  await evaluate("(()=>{const dt=new DataTransfer();dt.items.add(new File([Uint8Array.from("+
    JSON.stringify(backupBytes)+")],'wallpaper.aura'));"+
    "$('saverBackup').files=dt.files;$('saverBackup').dispatchEvent(new Event('change'));})()");
  await until("state.saver.image.bytes && state.saver.active==='image' && !saverBusy");
  assert.deepEqual([...uploaded.encoded],backupBytes);
  await evaluate("page('voice')");
  await until("$('voicePhrase').textContent==='Hey Kira' && $('voiceStatus').textContent==='Official WakeNet9' && $('nativeThreshold').value===''");
  snapshot.saver={...snapshot.saver,style:0,active:"ai"};
  snapshot.calendar={enabled:true,sync:true,night:false,h24:false,showing:false};
  snapshot.clock=oldClock;
  await evaluate("page('appearance');$('orb').click()");
  await until("state.character==='orb' && $('orb').getAttribute('aria-pressed')==='true'");
  await evaluate("page('animation');$('orb_quality').value='2';$('orb_quality').onchange();$('saveOrb').click()");
  await until("state.orb.quality===2 && state.orb.density===9");
  await openDashboard("192.168.4.1");
  await until("state.character==='orb' && state.orb.quality===2");
  await evaluate("page('animation');$('resetOrb').click()");
  await until("state.orb.quality===1 && state.orb.pulse && state.orb.rings");
  await evaluate("page('appearance')");
  assert.deepEqual(await evaluate("[...$('appearance').querySelectorAll('.lookName')].map(x=>x.textContent)"),["Aura","Auron","Aura Orb"]);
  assert.equal(await evaluate("/Aura Classic|Aura Purple/.test(document.body.textContent)"),false);
  await click("auron");
  await until("state.character==='auron' && $('heroImage').src.endsWith('/aura-auron.webp')");
  const auronSizes=[["desktop",1360,960],["mobile",412,915]];
  for(const [device,width,height] of auronSizes){
    await dimensions(device,width,height);
    await evaluate("page('overview')");
    await until("$('heroImage').complete && $('heroImage').naturalWidth>0");
    await screenshot(device+"-auron-overview",width,height);
    await evaluate("page('appearance')");
    await screenshot(device+"-auron-appearance",width,height);
    await evaluate("page('animation')");
    assert.equal(await evaluate("$('dressMotion').hidden && !$('hair_on').closest('article').hidden"),true);
    await screenshot(device+"-auron-animation",width,height);
  }
  await evaluate("$('hair_ds').value=88;$('hair_ds').oninput()");
  await until("state.animation.hair_ds===88 && !state.animation_saved");
  await click("saveMotion");
  await until("state.animation_saved && state.animation.hair_ds===88");
  assert.equal(persisted.auron.hair_ds,88);
  await openDashboard("192.168.4.1");
  await until("state.character==='auron' && state.animation.hair_ds===88");
  await evaluate("page('appearance');$('aura').click()");
  await until("state.character==='aura' && state.animation.hair_ds===60");
  saves=0;
  await evaluate("page('animation');$('breath_ds').value=24;$('hair_ds').value=80;$('dress_on').checked=false;$('hair_ds').oninput()");
  await until("state.animation.hair_ds===80 && !state.animation.dress_on && !state.animation_saved");
  assert.equal(await evaluate("$('dress_ds').disabled && $('dress_pct').disabled && !$('hair_ds').disabled"),true);
  assert.equal(await evaluate("$('hair_dsOut').textContent"),"8.0 s");
  assert.equal(saves,0);
  await evaluate("$('saveMotion').click()");
  await until("state.animation_saved && !motionBusy");
  assert.equal(saves,1);
  snapshot.half=true;
  await evaluate("page('advanced');$('bgwhite').click();$('showSubs').click();$('applyControls').click()");
  await until("state.white && state.half && state.subtitles && state.volume===65");
  await until("$('deviceSettingsFrame').contentWindow?.auraSaveDeviceSettings");
  const advancedDocument="$('deviceSettingsFrame').contentDocument";
  assert.equal(await evaluate("/Tavily|Remember BSSID/.test("+advancedDocument+".body.innerText)"),false);
  await evaluate("page('wifi');page('advanced')");
  assert.equal(await evaluate(advancedDocument+".querySelectorAll('.advanced-group').length"),2);
  await evaluate("(()=>{const doc="+advancedDocument+";doc.querySelector('.advanced-summary').click();doc.querySelector('#advanced-group0-0').click();$('bgblack').click();$('returnAura').click();})()");
  await until("$('feedback').textContent.includes('Review the device settings')");
  assert.equal(exitCalls,0);
  assert.equal(await evaluate("state.white"),true);
  rejectAdvanced=false;
  await evaluate("$('returnAura').click()");
  await until("$('feedback').textContent.includes('Rejoin your home Wi-Fi')");
  assert.equal(exitCalls,1);
  assert.equal(deviceSettings.group0,true);
  assert.equal(await evaluate("state.white"),false);
  await openDashboard("192.168.4.1");
  await evaluate("page('wifi')");
  await until("$('legacy').contentDocument?.querySelector('.passwordEye')");
  assert.equal(await evaluate("(()=>{const d=$('legacy').contentDocument,p=d.querySelector('#password');p.value='entered';d.querySelector('.passwordEye').click();return p.type==='text'&&p.value==='entered';})()"),true);
  const submit = "(()=>{const w=$('legacy').contentWindow,d=w.document;d.getElementById('ssid').value='Studio';const f=d.querySelector('form');f.requestSubmit();f.requestSubmit();})()";
  await evaluate("(()=>{const w=$('legacy').contentWindow, timer=w.setTimeout.bind(w);w.setTimeout=(fn,ms,...args)=>timer(fn,ms===60000?500:ms,...args);})()");
  for (joinResult of ["failure","lost","timeout","success"]) {
    const before=submissions;
    await evaluate(submit);
    await until("$('legacy').contentDocument.querySelector('#loadingOverlay')?.classList.contains('show')===false");
    assert.equal(submissions,before+1);
    if (joinResult==="success") {
      await until("$('feedback').textContent.includes('192.168.1.42')");
      await evaluate("refresh()");
      assert.ok(await evaluate("$('feedback').textContent.includes('project-aura.local')"));
    } else {
      const expected=joinResult==="failure"?"Authentication failed":"response unavailable";
      await until("!$('legacy').contentDocument.querySelector('#button').disabled && $('feedback').textContent.includes("+JSON.stringify(expected)+")");
    }
  }
  await openDashboard("192.168.4.1");
  await evaluate("page('weather')");
  assert.equal(await evaluate("$('search').disabled && !$('saveWeather').disabled"),true);
  snapshot.station_connected=true;
  snapshot.music.station_ready=true;
  await evaluate("refresh()");
  await until("!state.home && !$('search').disabled && !$('musicRefresh').disabled");
  const promptsBefore=await passwordPromptEvents();
  await click("weatherKeyReplace");
  assert.equal(await evaluate("$('reveal').hidden && $('key').type==='text'"),true);
  await enterText("key","a".repeat(32));
  await click("reveal");
  assert.equal(await evaluate("getComputedStyle($('key')).webkitTextSecurity"),"none");
  await click("reveal");
  assert.equal(await evaluate("getComputedStyle($('key')).webkitTextSecurity"),"disc");
  await enterText("city","London");
  await click("search");
  await until("$('cities').options.length===3");
  assert.equal(await evaluate("$('cityResults').textContent.includes('51.507')"),false);
  for (const [device,width,height] of modes) {
    await dimensions(device,width,height);
    await screenshot(device+"-city-results",width,height);
  }
  cityResponse=401;
  await evaluate("$('search').click()");
  await until("$('lookupStatus').textContent.includes('HTTP 401') && $('cityResults').hidden");
  cityResponse=200;
  await evaluate("$('search').click()");
  await until("$('cities').options.length===3 && !$('search').disabled");
  await evaluate("$('cities').value='0';$('cities').onchange();$('enabled').checked=true;$('saveWeather').click()");
  await until("state.key_saved && state.lat===51.5073 && $('key').value==='' && !$('observation').hidden");
  assert.equal(await evaluate("JSON.stringify(state).includes('a'.repeat(32))"),false);
  for (const [device,width,height] of modes) {
    await dimensions(device,width,height);
    await screenshot(device+"-weather-populated",width,height);
  }
  await evaluate("page('time');$('zonePicker').open=true");
  for (const [query,zone,offset] of [
    ["london","Europe/London","UTC+01:00"],
    ["kathmandu","Asia/Kathmandu","UTC+05:45"],
    ["st johns","America/St_Johns","UTC-02:30"],
    ["kolkata","Asia/Kolkata","UTC+05:30"]
  ]) {
    await evaluate("$('zonePicker').open=true");
    await until("zones.length>500 && $('zoneOptions').children.length>0");
    await pause(50);
    await evaluate("$('zoneFilter').value="+JSON.stringify(query)+";$('zoneFilter').oninput();$('zoneOptions').querySelector('button').click()");
    const setLabel=await evaluate("$('zoneLabel').textContent");
    await evaluate("refresh()");
    assert.equal(await evaluate("$('zoneLabel').textContent"),setLabel);
    await evaluate("$('saveTime').click()");
    await until("state.zone==="+JSON.stringify(zone)+" && $('offset').textContent==="+JSON.stringify(offset));
  }
  await evaluate("page('overview')");
  await evaluate("(()=>{const timeout=window.setTimeout.bind(window);window.setTimeout=(fn,ms,...args)=>timeout(fn,ms===5500?100:ms,...args);})()");
  delayed=true;
  await evaluate("refresh()");
  await until("failures===1");
  assert.equal(await evaluate("$('connection').textContent"),"Connected");
  await evaluate("refresh()");
  await until("$('connection').textContent==='Not Connected'");
  assert.equal(await evaluate("$('feedback').textContent.includes('took too long') && $('pageContents').inert"),true);
  for (const [device,width,height] of modes) {
    await dimensions(device,width,height);
    await screenshot(device+"-disconnected",width,height);
  }
  delayed=false;
  await evaluate("refresh()");
  await until("$('connection').textContent==='Connected' && $('feedback').textContent===''");
  home=true;
  snapshot.ip="192.168.1.42";
  await openDashboard("project-aura.local");
  await until("state.home && state.zone==='Asia/Kolkata'");
  await evaluate("page('music')");
  assert.equal(await evaluate("$('catalogStatus').textContent"),"Not Connected");
  catalogOK=false;
  await evaluate("$('musicRefresh').click()");
  await until("$('libraryNote').textContent.includes('Invalid catalog')");
  assert.equal(await evaluate("$('catalogStatus').classList.contains('online')"),false);
  catalogOK=true;
  await evaluate("$('musicRefresh').click()");
  await until("$('catalogStatus').textContent==='Connected' && $('catalogStatus').classList.contains('online')");
  for (const [device,width,height] of modes) {
    await dimensions(device,width,height);
    await screenshot(device+"-catalog-connected",width,height);
  }
  for (const host of ["project-aura.local","192.168.4.1"]) {
    home=host==="project-aura.local";
    snapshot.station_connected=home;
    await openDashboard(host);
    for (const config of [
      {page:"webSearch",prefix:"tavilyKey",input:"searchKey",eye:"showSearchKey",clear:"removeSearchKey",save:"saveSearch",status:"searchState",token:"fixture-tavily"},
      {page:"weather",prefix:"weatherKey",input:"key",eye:"reveal",clear:"clear",save:"saveWeather",status:"service",token:"b".repeat(32)}
    ]) {
      const {page:route,prefix,input,eye,clear,save,status,token}=config;
      await evaluate("page("+JSON.stringify(route)+")");
      const field="$("+JSON.stringify(input)+")";
      const show="$("+JSON.stringify(eye)+")";
      const notice="$("+JSON.stringify(prefix+"Saved")+")";
      const service="$("+JSON.stringify(status)+").textContent";
      assert.equal(await evaluate(field+".type==='text' && !"+field+".form && "+field+".autocomplete==='off' && "+field+".disabled"),true);
      assert.equal(await evaluate(show+".hidden && !document.querySelector('input[type=password],input[autocomplete=new-password]')"),true);
      await click(prefix+"Replace");
      assert.equal(await evaluate(show+".hidden"),true);
      await enterText(input,token);
      await click(eye);
      assert.equal(await evaluate("getComputedStyle("+field+").webkitTextSecurity"),"none");
      await click(eye);
      assert.equal(await evaluate("getComputedStyle("+field+").webkitTextSecurity"),"disc");
      const before=providerSaves.length;
      await click(save);
      await until(notice+".textContent==='API key saved' && "+field+".value==='' && "+show+".hidden");
      assert.equal(providerSaves.length,before+1);
      assert.equal(providerSaves.at(-1).key,token);
      assert.equal(await evaluate("location.hostname"),host);
      assert.equal(await evaluate(service),home?"Connected":"Awaiting Wi-Fi");
      assert.equal(await evaluate("$('connection').textContent"),"Connected");
      assert.equal(await evaluate("JSON.stringify([state,{...localStorage},{...sessionStorage}]).includes("+JSON.stringify(token)+")"),false);
      await openDashboard(host);
      await evaluate("page("+JSON.stringify(route)+")");
      assert.equal(await evaluate(notice+".textContent"),"API key saved");
      const replacement=route==="weather"?"c".repeat(32):"fixture-invalid-tavily";
      await click(prefix+"Replace");
      await enterText(input,replacement);
      await click(save);
      await until(notice+".textContent==='API key saved' && "+field+".disabled");
      assert.equal(providerSaves.at(-1).key,replacement);
      assert.equal(await evaluate(service),home?"Invalid API key":"Awaiting Wi-Fi");
      await click(prefix+"Replace");
      await click(save);
      await until(notice+".textContent==='API key saved' && "+field+".disabled");
      assert.equal("key" in providerSaves.at(-1),false);
      assert.equal("clear_key" in providerSaves.at(-1),false);
      await confirmClear(clear,false);
      assert.equal(await evaluate(notice+".textContent"),"API key saved");
      await confirmClear(clear,true);
      await until(notice+".textContent.includes('when you save')");
      await click(prefix+"Cancel");
      assert.equal(await evaluate(notice+".textContent"),"API key saved");
      await confirmClear(clear,true);
      await click(save);
      await until(notice+".textContent==='No API key saved'");
      assert.equal(providerSaves.at(-1).clear_key,true);
      assert.equal(await evaluate(service),"API key required");
    }
    await evaluate("page('music')");
    assert.equal(await evaluate("$('libraryURL').type==='url'&&!$('libraryURL').form&&$('libraryURL').name==='music_catalog_url'"),true);
    await click("libraryURL");
    await pause(100);
  }
  const promptsAfter=await passwordPromptEvents();
  assert.deepEqual(promptsAfter,promptsBefore,"Browser recorded a password manager UI event during API settings");
  console.log("Native browser typing, eye controls, confirmed clearing, and password-manager UI event counters passed on both addresses.");
  home=true;
  snapshot.station_connected=true;
  await openDashboard("project-aura.local");
  await evaluate("page('advanced')");
  assert.equal(await evaluate("$('deviceSettingsFrame').hidden && $('settingsMode').hidden && !document.getElementById('pairBox')"),true);
  assert.deepEqual(uncaught,[]);
  console.log("Desktop and mobile dashboard, both local addresses, provisioning transitions, service settings, and dropped/slow connection recovery passed.");

} finally {
  child.kill();
  server.close();
  await pause(200);
  await rm(profile, {
    recursive: true,
    force: true,
    maxRetries: 4,
    retryDelay: 100,
  });
}
