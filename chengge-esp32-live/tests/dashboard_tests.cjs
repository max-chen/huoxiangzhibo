// Offline dashboard contract checks; no browser, network or device is used.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const bytes = fs.readFileSync(path.join(__dirname, '../main/dashboard.html'));
const html = new TextDecoder('utf-8', {fatal:true}).decode(bytes);
assert.ok(!html.includes('\ufffd'), 'no replacement characters');
assert.ok(html.indexOf('<meta charset="utf-8">') < 1024, 'early UTF-8 declaration');
assert.ok(html.includes('<head>') && html.includes('</head>'), 'explicit head');
assert.ok(html.includes('成哥 ESP32 直播助手') && html.includes('20261012-volume-hud-r1'), 'Chinese branding and page version');
const defaults = fs.readFileSync(path.join(__dirname, '../sdkconfig.defaults'), 'utf8');
assert.ok(/^CONFIG_WS_BUFFER_SIZE=4096$/m.test(defaults), 'HTTP Upgrade buffer differs from frame buffer');
const handler = fs.readFileSync(path.join(__dirname, '../main/dashboard.cpp'), 'utf8');
assert.ok(!handler.includes('httpd_resp_send_err('), 'SDK error helper must not override UTF-8');
assert.ok(handler.includes('return utf8_page('), 'page uses tested UTF-8 sender');
assert.ok(handler.includes('sockaddr_storage local{};') && handler.includes('dashboard_access(local, n, ip.c_str()'), 'full dual-stack destination checked');
for (const check of ['DashboardAccess::allowed', 'WWW-Authenticate', 'dashboard_token_allowed(token, csrf.c_str())']) assert.ok(handler.includes(check), 'production access policy: ' + check);
assert.ok(!handler.includes('cJSON_AddStringToObject(j, "control_code"'), 'screen-only credential not returned to HTTP clients');
assert.ok(handler.includes('return DashboardAccess::denied;'), 'malformed access headers denied');
assert.ok(html.includes('<b>admin</b>') && html.includes('<b>123456</b>') && html.includes('不要映射到公网'), 'LAN access guidance');
const probe = fs.readFileSync(path.join(__dirname, '../main/dashboard_probe.cpp'), 'utf8');
assert.ok(probe.includes('err == ESP_ERR_NOT_SUPPORTED && status == 401 && p.challenge'), 'disabled automatic auth preserves only real 401 challenges');
assert.ok(probe.includes('CHENGGE_LAN_HTTP_SELFTEST') && probe.includes('invalid.status == 400'), 'LAN diagnostic tests login and read-only invalid-config rejection');

const ids = [...html.matchAll(/id="([^"]+)"/g)].map(m => m[1]);
assert.equal(new Set(ids).size, ids.length, 'unique IDs');
class Element {
  constructor() { this.value=''; this.checked=false; this.textContent=''; this.children=[]; this.files=[]; }
  append(x) { this.children.push(x); }
  replaceChildren() { this.children=[]; }
}
const elements = Object.fromEntries(ids.map(x=>[x,new Element()]));
const calls=[];
let restartRequired=false;
let scan={state:'ready',generation:1,networks:[{ssid:'<img src=x>',rssi:-40,security:'WPA2',supported:true,open:false},{ssid:'Guest',rssi:-60,security:'开放',supported:true,open:true}]};
const status={csrf:'test-csrf', config:{ssid:'test', room_url:'', products:'', auto_reply:false,
  tts_provider:'minimax', minimax_voice:'male-qn-jingying', tts_region:'', tts_voice:'zh-CN-YunxiNeural', tts_enabled:false, volume:25, speech_rate:120,
  has_deepseek_key:false,has_tts_key:false},counts:{},audio_state:'idle',audio_driver_ready:true};
const events=[{type:'danmaku',nickname:'<script>bad()</script>',user_id:'9007199254740993',
  content:'<img src=x onerror=bad()>',received_time:'0',reply:'成哥测试',reply_status:'audio_playing'}];
const sandbox={console,TextDecoder,Uint8Array,setTimeout:()=>0,
  document:{getElementById:id=>{assert.ok(elements[id],`existing ID ${id}`);return elements[id];},
    createElement:()=>new Element()},
  fetch:async(url,opts)=>{calls.push({url,opts});return {ok:true,json:async()=>url==='/api/status'?status:url==='/api/events'?events:url==='/api/wifi/scan'?scan:{saved:true,restart_required:restartRequired},text:async()=>''};}};
(async()=>{
  const ctx=vm.createContext(sandbox);
  vm.runInContext(html.split('<script>')[1].split('</script>')[0],ctx);
  // Wait for the initial async poll to finish; scheduled repolls are stubbed out.
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(calls.map(c=>c.url),['/api/status','/api/events','/api/wifi/scan']);
  assert.ok(/<select id="ssid">/.test(html), 'SSID is selected, not typed');
  assert.ok(elements.ssid.children.some(e=>e.textContent.includes('<img src=x>')), 'SSID is safe plain text');
  assert.equal(elements.ssid.value,'test','unseen saved SSID retained');
  elements.ssid.value='Guest';elements.wifi_password.value='old';elements.ssid.onchange();
  assert.equal(elements.wifi_password.value,'');assert.equal(elements.clear_wifi_password.checked,true);
  assert.equal(elements.wifi_password.disabled,true);
  elements.ssid.value='<img src=x>';elements.ssid.onchange();
  assert.equal(elements.clear_wifi_password.checked,false);assert.equal(elements.wifi_password.disabled,false);
  scan={...scan,generation:2};await vm.runInContext('updateWifiScan()',ctx);
  assert.equal(elements.ssid.value,'<img src=x>','refresh preserves user selection');
  elements.ssid.value='';elements.ssid.onchange();
  scan={...scan,generation:3};await vm.runInContext('updateWifiScan()',ctx);
  assert.equal(elements.ssid.value,'','refresh preserves explicit cleared selection');
  elements.ssid.value='<img src=x>';elements.ssid.onchange();
  await elements.scan_wifi.onclick();
  const start=calls.find(c=>c.url==='/api/wifi/scan'&&c.opts.method==='POST');
  assert.equal(start.opts.headers['X-Device-Token'],'test-csrf');
  scan={...scan,state:'scanning'};await vm.runInContext('updateWifiScan()',ctx);
  assert.equal(elements.scan_wifi.disabled,true);
  scan={...scan,state:'error',error:'test-error'};await vm.runInContext('updateWifiScan()',ctx);
  assert.ok(elements.wifi_scan_state.textContent.includes('test-error'));
  assert.equal(elements.tts_provider.value,'minimax');
  assert.equal(elements.azure_region.hidden,true);
  assert.equal(elements.minimax_voice.value,'male-qn-jingying');
  elements.tts_key.value='old-provider-key'; elements.tts_provider.value='azure'; elements.tts_provider.onchange();
  assert.equal(elements.tts_key.value,''); assert.equal(elements.azure_region.hidden,false);
  elements.tts_provider.value='minimax';elements.tts_provider.onchange();
  await elements.pause.onclick();assert.equal(calls.at(-1).url,'/api/control/pause');
  assert.equal(calls.at(-1).opts.headers['X-Device-Token'],'test-csrf');
  await elements.voice_test.onclick();assert.equal(calls.at(-1).url,'/api/audio/voice-test');
  assert.equal(calls.at(-1).opts.headers['X-Device-Token'],'test-csrf');
  assert.equal(elements.tts_enabled.checked,false);
  assert.equal(elements.speech_rate.value,120);
  assert.equal(elements.tts_key.value,'');
  assert.equal(elements.deepseek_key.value,'');
  const filterId=ids.find(x=>x==='filter');elements[filterId].value='all';
  vm.runInContext('render()',ctx);
  const text=Object.values(elements).flatMap(e=>e.children).flatMap(e=>[e,...e.children]).map(e=>e.textContent).join('\n');
  assert.ok(text.includes('<script>bad()</script>'), 'untrusted text remains plain text');
  assert.ok(text.includes('9007199254740993'),'large user ID preserved');
  assert.ok(text.includes('正在播放'),'reply state translated');
  await elements.audio_test.onclick();
  let c=calls.at(-1);assert.equal(c.url,'/api/audio/test');
  assert.equal(c.opts.method,'POST');assert.equal(c.opts.headers['X-Device-Token'],'test-csrf');
  await elements.local_tts_test.onclick();assert.equal(calls.at(-1).url,'/api/audio/local-test');
  assert.equal(calls.at(-1).opts.headers['X-Device-Token'],'test-csrf');
  elements.voice_file.files=[{name:'evil.dat',size:2938039}];
  await elements.voice_install.onclick();assert.ok(elements.voice_feedback.textContent.includes('请选择'));
  assert.ok(!elements.status.textContent.includes('未验收'));
  await elements.audio_stop.onclick();assert.equal(calls.at(-1).url,'/api/audio/stop');
  elements.wifi_password.value='unit-test-password';elements.deepseek_key.value='unit-test-key';elements.tts_key.value='unit-test-tts';
  elements.volume.value='25';elements.speech_rate.value='120';
  await elements.save.onclick();c=calls.at(-1);assert.equal(c.url,'/api/config');
  const body=JSON.parse(c.opts.body);assert.equal(body.tts_enabled,false);assert.equal(body.speech_rate,120);
  assert.equal(body.tts_key,'unit-test-tts');
  assert.ok(elements.toast.textContent.includes('即时生效'));
  restartRequired=true;
  assert.equal(body.tts_provider,'minimax'); assert.equal(body.minimax_voice,'male-qn-jingying');
  assert.ok(!('volume' in body),'untouched UI must not overwrite physical-key volume');
  elements.volume.value='35';elements.volume.oninput();await elements.save.onclick();
  assert.equal(JSON.parse(calls.at(-1).opts.body).volume,35);
  assert.ok(elements.toast.textContent.includes('重启设备'));
  for(const key of ['wifi_password','deepseek_key','tts_key']) assert.equal(elements[key].value,'');
  elements.product_file.files=[{name:'bad.exe',size:3}];
  await elements.product_file.onchange();assert.ok(elements.toast.textContent.includes('导入失败'));
  console.log('PASS dashboard offline contract: safe rendering, TTS defaults, CSRF actions, settings, secret clearing and scanned Wi-Fi selection');
})().catch(e=>{console.error(e);process.exitCode=1;});
