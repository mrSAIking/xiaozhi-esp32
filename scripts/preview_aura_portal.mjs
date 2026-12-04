// Browser-level smoke test and reproducible screenshots using a local Chromium installation.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { createServer } from "node:http";
import { mkdtemp, readFile, writeFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { setTimeout as pause } from "node:timers/promises";
const web = "main/boards/anime-companion-s3/web/",
  vendor = "components/78__esp-wifi-connect/assets/";
const orbDefaults={density:6,rotation:5,glow:6,breathing:5,response:6,size:9,quality:1,pulse:true,rings:true};
const classicDefaults={breath_on:true,hand_on:true,breath_ds:36,hand_ds:40,breath_pct:100,hand_pct:100};
const purpleDefaults={...classicDefaults,breath_ds:45,breath_pct:50,hand_ds:60,hand_pct:30,hair_on:true,hair_ds:60,hair_pct:25,dress_on:true,dress_ds:55,dress_pct:20};
const motion={classic:{...classicDefaults},purple:{...purpleDefaults}};
const snapshot = {
  orb:{...orbDefaults},
  voice:{engine:"Official WakeNet9",phrase:"Hey Kira",wake:true,single:false,ack:true,interrupt:true},
  music:{enabled:true,station_ready:false,fetching:false,url:"https://raw.githubusercontent.com/example/aura-music/main/songs.json",library:"Cached library",state:"Idle",active:false,count:2,revision:1,synced:0,title:"",ms:0},
  animation:{...purpleDefaults},animation_saved:true,
  internal_free:201240,psram_free:6870280,build:"8c27f1ba3dca",
  character:"purple", home: false, white:false, half:false, subtitles:false, volume:65,
  enabled: false,
  city: "",
  country: "",
  units: "metric",
  zone: "Asia/Kolkata",
  automatic: true,
  h24: false,
  zones: ["Asia/Kolkata", "Europe/London"],
  firmware: "2.6.0", board:"anime-companion-s3",
  ip: "192.168.4.1",
  clock: { synchronized: false },
  cities: [],
  tavily:{enabled:true,key_saved:false,status:"API key required",last_success:0},station_connected:false,
  weather_status: "Disabled",
};
let home = false, disconnected = false, persisted={classic:{...classicDefaults},purple:{...purpleDefaults}}, saves=0;
let joinResult = "failure", submissions = 0;
const server = createServer(async (req, res) => {
  const route = new URL(req.url, "http://localhost").pathname;
  if (route === "/api/aura") {
    if(disconnected){res.writeHead(503);res.end("Connection unavailable");return;}
    assert.equal(req.headers.authorization, undefined);
    if (req.method === "POST") {
      assert.equal(req.headers["x-aura-request"], "1");
      let raw = "";
      for await (const part of req) raw += part;
      const p = JSON.parse(raw);
      if(p.action==="music_list"){
        const songs=[{id:"a",title:"Studio tone",artist:"Project Aura",duration:4},{id:"b",title:"Evening test",artist:"Project Aura",duration:8}]
          .filter(t=>t.title.toLowerCase().includes(p.query.toLowerCase()));
        res.setHeader("content-type","application/json");res.end(JSON.stringify({songs,total:songs.length}));return;
      }

      if(p.action==="music_test" || p.action==="music_refresh"){
        assert.equal(snapshot.music.station_ready,true);
        snapshot.music.library="Verified";snapshot.music.revision++;
      }
      if(p.action==="music_play"){snapshot.music.active=true;snapshot.music.state="Playing";snapshot.music.title="Studio tone";snapshot.music.artist="Project Aura";snapshot.music.ms=1400;snapshot.music.duration=4;}
      if(p.action==="music_stop"){snapshot.music.active=false;snapshot.music.state="Idle";}
      if (p.action === "appearance" || p.action==="volume") Object.assign(snapshot,p);
      if(p.action==="orb"){
        const {action,defaults,...settings}=p;
        snapshot.orb=defaults ? {...orbDefaults} : settings;
      }
      if(["animation","preview_animation"].includes(p.action)){
        const {action,animation_view,...settings}=p;
        assert.ok(animation_view==="classic" || animation_view==="purple");
        motion[animation_view]=settings;
        if(action==="animation"){persisted[animation_view]={...settings};saves++;}
      }
      if (p.action === "tavily"){
        snapshot.tavily.enabled=p.enabled;
        if("key" in p)snapshot.tavily.key_saved=!!p.key;
        snapshot.tavily.status=!p.enabled?"Disabled":snapshot.tavily.key_saved?"Untested":"API key required";
      }
      if(p.action==="test_tavily")snapshot.tavily.status="Operational";
      if (p.action === "time") {
        snapshot.zone = p.zone;
        snapshot.h24 = p.h24;
      }
      if (p.action === "test") {
        res.writeHead(400);
        res.end("Offline. Save settings and validate on home Wi-Fi.");
        return;
      }
    }
    res.setHeader("content-type", "application/json");
    const visual=snapshot.character==="purple" ? "purple" : "classic";
    snapshot.animation=motion[visual];
    snapshot.animation_saved=JSON.stringify(motion[visual])===JSON.stringify(persisted[visual]);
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
  const files = {
    "/": [web + "portal.html", "text/html"],
    "/done.html": [web + "portal.html", "text/html"],
    "/aura-logo.webp": [web + "aura_logo.webp", "image/webp"],
    "/network": [vendor + "wifi_configuration.html", "text/html"],
    "/advanced.js": [vendor + "wifi_config_group.js", "text/javascript"],
  };
  if (files[route]) {
    res.setHeader("content-type", files[route][1]);
    res.end(await readFile(files[route][0]));
    return;
  }
  res.setHeader("content-type", "application/json");
  const fixtures={
    "/scan":{aps:[{ssid:"Studio",rssi:-52,authmode:3},{ssid:"Guest",rssi:-67,authmode:3}]},
    "/saved/list":["Studio"],
    "/advanced/config":["Tavily search","OTA updates","Sleep settings"].map((title,i)=>({
      id:"group"+i,title,fields:[{id:"enabled",label:"Enable",type:"boolean"}],values:{enabled:false}})),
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
child.stdio[4].setEncoding("utf8");
child.stdio[4].on("data", (chunk) => {
  buf += chunk;
  let i;
  while ((i = buf.indexOf("\0")) >= 0) {
    const m = JSON.parse(buf.slice(0, i));
    buf = buf.slice(i + 1);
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
  for (const [name, width, height] of [
    ["desktop", 1360, 960],
    ["mobile", 412, 915],
  ]) {
    await call("Emulation.setDeviceMetricsOverride", {
      width,
      height,
      deviceScaleFactor: 1,
      mobile: name === "mobile",
    });
    await openDashboard("192.168.4.1");
    await until("document.getElementById('ip')?.textContent==='192.168.4.1'");
    await until("Array.from(document.images).every(i=>i.complete)");
    assert.ok(
      await evaluate("document.documentElement.scrollWidth<=innerWidth"),
    );
    for(const id of ["overview","animation","appearance","audio","voice","wifi","music","weather","webSearch","services","time","advanced"]){
      await evaluate("page("+JSON.stringify(id)+")");
      if(id==="wifi" || id==="advanced") await until("$('legacy').contentDocument?.getElementById('ssid')!=null");
      await pause(160);
      assert.ok(await evaluate("document.documentElement.scrollWidth<=innerWidth"),name+" "+id);
      const metrics=await call("Page.getLayoutMetrics");
      const shot=await call("Page.captureScreenshot",{format:"png",captureBeyondViewport:true,
        clip:{x:0,y:0,width,height:Math.max(height,metrics.cssContentSize.height),scale:1}});
      const suffix=id==="overview"?"":("-"+id);
      await writeFile(web+name+suffix+"-preview.png",Buffer.from(shot.data,"base64"));
    }
    await evaluate("page('appearance');$('orb').click()");
    await until("state.character==='orb' && $('orb').getAttribute('aria-pressed')==='true' && $('characterAppearance').hidden");
    await evaluate("page('animation')");
    await until("!$('orbForm').hidden && $('characterMotion').hidden");
    assert.ok(await evaluate("document.documentElement.scrollWidth<=innerWidth"));
    const orbMetrics=await call("Page.getLayoutMetrics");
    const orbShot=await call("Page.captureScreenshot",{format:"png",captureBeyondViewport:true,
      clip:{x:0,y:0,width,height:Math.max(height,orbMetrics.cssContentSize.height),scale:1}});
    await writeFile(web+name+"-orb-settings-preview.png",Buffer.from(orbShot.data,"base64"));
    await evaluate("$('orb_quality').value='2';$('orb_quality').onchange();$('saveOrb').click()");
    await until("state.orb.quality===2 && state.orb.density===9");
    await openDashboard("192.168.4.1");
    await until("state.character==='orb' && state.orb.quality===2");
    await evaluate("page('animation');$('resetOrb').click()");
    await until("state.orb.quality===1 && state.orb.pulse && state.orb.rings");
    await evaluate("page('appearance');$('purple').click()");
    await until("state.character==='purple' && !$('characterMotion').hidden");
  }
  {
  await evaluate("page('animation');$('breath_ds').value=24;$('hair_ds').value=80;$('dress_on').checked=false;$('hair_ds').oninput()");
  await until("state.animation.hair_ds===80 && !state.animation.dress_on");
  assert.equal(await evaluate("$('dress_ds').disabled && $('dress_pct').disabled && !$('hair_ds').disabled"),true);
  const ids=await evaluate("Array.from(document.querySelectorAll('[id]'),e=>e.id)");
  assert.equal(new Set(ids).size,ids.length);
  assert.equal(await evaluate("$('hair_dsOut').textContent"),"8.0 s");
  await until("state.animation.breath_ds===24 && !state.animation_saved");
  assert.equal(saves,0);
  await evaluate("$('saveMotion').click()");
  await until("state.animation_saved && !motionBusy");
  assert.equal(saves,1);
  await evaluate("page('appearance');$('classic').click()");
  await until("state.character==='classic' && $('classic').getAttribute('aria-pressed')==='true'");
  assert.equal(await evaluate("document.querySelector('.purpleMotion').hidden && Number($('breath_ds').value)===36"),true);
  await evaluate("$('purple').click()");
  await until("state.character==='purple' && document.querySelector('#halfView .art').classList.contains('purpleArt')");
  await evaluate("$('bgwhite').click();$('bodyMode').value='half';$('showSubs').click();$('applyControls').click()");
  await until("state.white && state.half && state.subtitles && state.volume===65");
  await evaluate("$('mobileNav').click();document.querySelector('[data-page=audio]').click();$('volume').value=25;$('applyVolume').click()");
  await until("state.volume===25 && state.white && state.subtitles");
  await evaluate("page('weather');$('key').value='new';$('reveal').click();");
  assert.equal(await evaluate("getComputedStyle($('key')).webkitTextSecurity"),"none");
  await evaluate("$('reveal').click()");
  assert.equal(await evaluate("getComputedStyle($('key')).webkitTextSecurity"),"disc");
  assert.equal(await evaluate("$('key').type"), "text");
  await evaluate("$('clear').click();$('test').click()");
  assert.equal(await evaluate("$('test').disabled && $('weatherHint').textContent.includes('hotspot')"),true);
  await evaluate("page('webSearch')");
  assert.equal(await evaluate("$('testSearch').disabled"),true);
  await evaluate(
    "page('time');$('zone').value='Europe/London';$('saveTime').click()",
  );
  await until("state.zone==='Europe/London'");
  await evaluate("page('wifi')");
  await until("$('legacy').contentDocument?.getElementById('ssid')!=null");
  await evaluate("page('advanced')");
  await until(
    "$('legacy').contentDocument?.getElementById('advanced-tab')?.classList.contains('active')",
  );
  disconnected=true;
  await evaluate("refresh()");
  await until("$('connection').textContent==='Disconnected'");
  disconnected=false;
  await evaluate("refresh()");
  await until("$('connection').textContent==='Aura hotspot' && $('feedback').textContent===''");
  await evaluate("page('wifi')");
  await until("$('legacy').contentWindow.location.search==='?panel=wifi' && $('legacy').contentDocument.readyState==='complete' && $('legacy').contentDocument?.querySelector('form[action=\"/submit\"]')");
  const submit = "(()=>{const w=$('legacy').contentWindow,d=w.document;d.getElementById('ssid').value='Studio';const f=d.querySelector('form');f.requestSubmit();f.requestSubmit();})()";
  await evaluate("(()=>{const w=$('legacy').contentWindow, timer=w.setTimeout.bind(w);w.setTimeout=(fn,ms,...args)=>timer(fn,ms===60000?500:ms,...args);})()");
  for (joinResult of ["failure","lost","timeout","success"]) {
    const before = submissions;
    await evaluate(submit);
    await until("$('legacy').contentDocument.querySelector('#loadingOverlay')?.classList.contains('show')===false");
    assert.equal(submissions,before+1);
    if (joinResult === "success") {
      await until("$('feedback').textContent.includes('192.168.1.42')");
      disconnected=true;
      await evaluate("refresh()");
      assert.ok(await evaluate("$('feedback').textContent.includes('project-aura.local')"));
      disconnected=false;
    } else {
      const expected = joinResult === "failure" ? "Authentication failed" : "response unavailable";
      await until("!$('legacy').contentDocument.querySelector('#button').disabled && $('feedback').textContent.includes("+JSON.stringify(expected)+")");
    }
  }
  await openDashboard("192.168.4.1");
  // Discard unsaved RAM edits and recreate the simulated device from its saved record.
  await evaluate("page('animation');$('hand_pct').value=17;$('hand_pct').oninput()");
  await until("state.animation.hand_pct===17 && !state.animation_saved");
  motion.purple={...persisted.purple};
  await evaluate("page('music')");
  await until("$('musicTest').disabled && $('musicRefresh').disabled && $('musicNetwork').textContent.includes('setup hotspot')");
  snapshot.music.station_ready=true;
  await evaluate("refresh()");
  await until("!state.home && !$('musicTest').disabled && !$('musicRefresh').disabled");
  await evaluate("$('musicTest').click()");
  await until("state.music.library==='Verified' && !$('musicTest').disabled");
  snapshot.music.fetching=true;
  await evaluate("refresh()");
  await until("$('musicTest').disabled && $('musicRefresh').disabled");
  snapshot.music.fetching=false;snapshot.music.station_ready=false;
  await evaluate("refresh()");
  await until("!state.music.station_ready && $('musicRefresh').disabled");
  home = true; snapshot.station_connected=true; snapshot.music.station_ready=true;
  await openDashboard("project-aura.local");
  await until("state?.home===true");
  await evaluate("page('music')");
  await until("$('songList').querySelector('button') && !$('songList').querySelector('button').disabled");
  await evaluate("$('songList').querySelector('button').click()");
  await until("state.music.active");
  for(const [device,width,height] of [["mobile",412,915],["desktop",1360,960]]){
    await call("Emulation.setDeviceMetricsOverride",{width,height,deviceScaleFactor:1,mobile:device==="mobile"});
    const metrics=await call("Page.getLayoutMetrics");
    const shot=await call("Page.captureScreenshot",{format:"png",captureBeyondViewport:true,
      clip:{x:0,y:0,width,height:Math.max(height,metrics.cssContentSize.height),scale:1}});
    await writeFile(web+device+"-home-music-preview.png",Buffer.from(shot.data,"base64"));
  }
  await evaluate("$('musicStop').click()");
  await until("!state.music.active");
  assert.equal(await evaluate("['key','searchKey'].every(k=>$(k).type==='text'&&$(k).autocomplete==='off'&&!$(k).spellcheck)"),true);
  await evaluate("page('webSearch');$('searchKey').value='fixture-only';$('saveSearch').click()");
  await until("state.tavily.key_saved && $('searchKey').value===''");
  assert.equal(await evaluate("JSON.stringify(state).includes('fixture-only')"),false);
  await evaluate("$('testSearch').click()");
  await until("state.tavily.status==='Operational'");
  await evaluate("page('services')");
  assert.equal(await evaluate("$('serviceLog').hidden"),false);
  for(const [device,width,height] of [["mobile",412,915],["desktop",1360,960]]){
    await call("Emulation.setDeviceMetricsOverride",{width,height,deviceScaleFactor:1,mobile:device==="mobile"});
    const metrics=await call("Page.getLayoutMetrics");
    const shot=await call("Page.captureScreenshot",{format:"png",captureBeyondViewport:true,
      clip:{x:0,y:0,width,height:Math.max(height,metrics.cssContentSize.height),scale:1}});
    await writeFile(web+device+"-home-services-preview.png",Buffer.from(shot.data,"base64"));
  }
  await evaluate("page('webSearch');$('removeSearchKey').click();$('saveSearch').click()");
  await until("!state.tavily.key_saved && $('testSearch').disabled");
  await evaluate("page('animation')");
  assert.equal(await evaluate("Number($('breath_ds').value)"),24);
  assert.equal(await evaluate("Number($('hand_pct').value)"),30);
  assert.equal(await evaluate("Number($('hair_ds').value)===80 && !$('dress_on').checked"),true);
  await evaluate("page('advanced')");
  assert.equal(
    await evaluate("$('legacy').hidden && !document.getElementById('pairBox')"),
    true,
  );
  console.log(
    "Responsive screenshots, offline weather, settings, embedded provisioning panels and direct home access passed.",
  );
  }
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
