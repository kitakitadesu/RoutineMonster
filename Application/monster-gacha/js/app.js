/* =====================================================================
   1) DEVICE ADAPTER — คุยกับบอร์ดผ่าน Bluetooth (BLE)
   ---------------------------------------------------------------------
   คำสั่งที่แอปส่งออก (cmd, payload):
     servo  {angle:180, reason:"auto"|"mission"|"test", prize}
     eyes   {theme, anim, iris}
     sleep  {enabled, start:"HH:MM", end:"HH:MM", mute}
     state  {sleeping:bool, mute:bool}
     level  {level, poses:[...]}
     progress {points, threshold}   ← ให้จอตาแสดงจุดความคืบหน้า
     time   {epoch}                 ← เวลาปัจจุบัน (บอร์ดไม่มีเน็ต)
   เหตุการณ์ที่รับเข้า:
     {"event":"coin","coin":"<รหัสเหรียญ>"}
     {"event":"servo_done"}  (ไม่บังคับ)
   ===================================================================== */
const Device = {
  mode: 'mock', connected: false,

  // mode: 'ble' = บอร์ดจริงผ่าน Bluetooth, 'mock' = จำลอง (ไม่ต่อบอร์ด)
  async connect(mode, gesture = false){
    this.mode = mode === 'mock' ? 'mock' : 'ble';
    if (this.mode === 'mock' && this.bleDev && this.bleDev.gatt.connected) this.bleDev.gatt.disconnect();
    this.connected = false;
    if (this.mode === 'mock'){ setConn('mock', 'โหมดจำลอง'); return; }
    return this.connectBle(gesture);
  },

  async send(cmd, payload = {}){
    console.log('[Device] →', cmd, payload);
    if (this.mode === 'mock') return true;
    // ยังไม่ได้เชื่อม: ไม่ต้องเตือน พอเชื่อมแล้ว pushAll() จะส่งค่าล่าสุดทั้งหมดให้หุ่นเอง
    if (!this.connected || !this.bleRx){
      if (cmd === 'servo' || cmd === 'pose') toast('🔵 ยังไม่ได้เชื่อม Bluetooth · หุ่นยังไม่ได้รับคำสั่งนี้');   // คำสั่งที่ผู้ใช้กดเอง ต้องบอก
      return false;
    }
    try{ return await this.bleWrite(JSON.stringify({cmd, ...payload}) + '\n'); }
    catch(e){ console.warn(e); }
    toast('ส่งคำสั่งไปหุ่นไม่สำเร็จ · ลองเชื่อม Bluetooth ใหม่'); return false;
  },

  /* ---- Bluetooth (BLE, Nordic UART) · ใช้ได้กับ Chrome / Edge บนคอมและ Android ---- */
  BLE_SVC: '6e400001-b5a3-f393-e0a9-e50e24dcca9e',
  BLE_RX:  '6e400002-b5a3-f393-e0a9-e50e24dcca9e',   // เว็บ → บอร์ด
  BLE_TX:  '6e400003-b5a3-f393-e0a9-e50e24dcca9e',   // บอร์ด → เว็บ
  bleDev: null, bleRx: null, _bleBuf: '', _bleQ: Promise.resolve(),

  async connectBle(gesture){
    if (!navigator.bluetooth){ setConn('', 'เบราว์เซอร์นี้ไม่รองรับ Bluetooth · ใช้ Chrome หรือ Edge'); return; }
    try{
      if (!this.bleDev && navigator.bluetooth.getDevices){          // เคยจับคู่แล้ว ต่อเองได้ไม่ต้องกด
        const list = await navigator.bluetooth.getDevices();
        this.bleDev = list.find(d => (d.name || '').startsWith('RoutineMonster')) || null;
      }
      if (!this.bleDev){
        if (!gesture){ setConn('', '🔵 แตะตรงนี้เพื่อเชื่อม Bluetooth'); return; }
        this.bleDev = await navigator.bluetooth.requestDevice({
          filters:[{namePrefix:'RoutineMonster'}, {services:[this.BLE_SVC]}], optionalServices:[this.BLE_SVC]
        });
      }
      const dev = this.bleDev;
      if (!dev._mgBound){
        dev._mgBound = true;
        dev.addEventListener('gattserverdisconnected', () => {
          if (this.bleDev !== dev || this.mode !== 'ble') return;
          this.connected = false; this.bleRx = null; setConn('', 'Bluetooth หลุด · กำลังลองใหม่…');
          setTimeout(() => { if (this.bleDev === dev && this.mode === 'ble' && !this.connected) this.connectBle(false); }, 3000);
        });
      }
      setConn('', 'กำลังเชื่อม Bluetooth…');
      const gatt = await dev.gatt.connect();
      const svc = await gatt.getPrimaryService(this.BLE_SVC);
      this.bleRx = await svc.getCharacteristic(this.BLE_RX);
      const tx = await svc.getCharacteristic(this.BLE_TX);
      tx.addEventListener('characteristicvaluechanged', e => this.onBleData(e.target.value));
      await tx.startNotifications();
      this._bleBuf = ''; this.connected = true;
      setConn('on', 'เชื่อม Bluetooth แล้ว · ' + (dev.name || 'RoutineMonster'));
      App.pushAll();
    }catch(e){
      console.warn(e); this.connected = false;
      if (e.name === 'NotFoundError') setConn('', '🔵 ยังไม่ได้เลือกอุปกรณ์ · แตะเพื่อลองใหม่');
      else { setConn('', 'เชื่อม Bluetooth ไม่ได้ · กำลังลองใหม่…');
             if (this.bleDev) setTimeout(() => { if (this.mode === 'ble' && !this.connected) this.connectBle(false); }, 4000); }
    }
  },

  onBleData(dv){
    this._bleBuf += new TextDecoder().decode(dv);
    let i;
    while ((i = this._bleBuf.indexOf('\n')) >= 0){
      const line = this._bleBuf.slice(0, i).trim(); this._bleBuf = this._bleBuf.slice(i + 1);
      if (line) try{ App.onDeviceMessage(JSON.parse(line)); }catch(e){ console.warn('bad ble msg', line); }
    }
  },

  // ส่งทีละ 20 ไบต์ เรียงคิวกัน (BLE ส่งพร้อมกันหลายอันไม่ได้)
  bleWrite(text){
    const bytes = new TextEncoder().encode(text);
    const job = this._bleQ.then(async () => {
      for (let i = 0; i < bytes.length; i += 20){
        if (!this.bleRx) throw new Error('ble gone');
        await this.bleRx.writeValueWithResponse(bytes.slice(i, i + 20));
      }
      return true;
    });
    this._bleQ = job.catch(() => {});
    return job;
  }
};

/* =====================================================================
   2) STATE
   ===================================================================== */
// ท่าบนจอที่บอร์ดวาดได้ (id ต้องตรงกับ POSE_NAMES ในโค้ดบอร์ด)
const POSES = [
  {id:'blink', name:'กะพริบตา'}, {id:'happy', name:'ยิ้มตาหยี'}, {id:'wink', name:'ขยิบตา'},
  {id:'star', name:'ตาเป็นดาว ⭐'}, {id:'heart', name:'ตาหัวใจ 💖'}, {id:'fire', name:'ตาไฟลุก 🔥'},
  {id:'crown', name:'มงกุฎเรืองแสง 👑'}, {id:'none', name:'(ไม่มีท่า)'},
];
const PLAYABLE = ['happy','wink','star','heart','fire','crown']; // blink = กะพริบตาปกติอยู่แล้ว
const KEY = 'monsterGacha.v1';
const DEFAULT = {
  points: 0, threshold: 5, lowAt: 3, capacity: 20,
  prizes: [
    {name:'สติกเกอร์ไดโนเสาร์', qty:5},
    {name:'ยางลบรูปผลไม้', qty:4},
    {name:'พวงกุญแจมินิ', qty:3},
    {name:'คูปองเลือกนิทาน', qty:2},
  ],
  coins: [
    {id:'C1', name:'แปรงฟัน', pts:1},
    {id:'C2', name:'ทำการบ้าน', pts:2},
    {id:'C3', name:'เก็บของเล่น', pts:1},
    {id:'C4', name:'อ่านหนังสือ', pts:2},
  ],
  eyes: {theme:'classic', anim:'look', iris:'#3fa9f5'},
  sleep: {enabled:true, start:'20:30', end:'07:00', mute:true},
  xp: 0, bestStreak: 0, bonusDays: [],
  log: [],
  conn: {mode:'ble'},
  levels: [
    {xp:0,   name:'ไข่มอนสเตอร์', pose:'กะพริบตา', poseId:'blink'},
    {xp:15,  name:'เบบี้มอน', pose:'ยิ้มตาหยี', poseId:'happy'},
    {xp:40,  name:'มอนจิ๋ว', pose:'ขยิบตา', poseId:'wink'},
    {xp:80,  name:'มอนซน', pose:'ตาเป็นดาว ⭐', poseId:'star'},
    {xp:140, name:'มอนหนุ่ม', pose:'ตาหัวใจ 💖', poseId:'heart'},
    {xp:220, name:'มอนผู้กล้า', pose:'ตาไฟลุก 🔥', poseId:'fire'},
    {xp:330, name:'ราชามอนสเตอร์', pose:'มงกุฎเรืองแสง 👑', poseId:'crown'},
  ],
  admin: {hash:null, salt:'', autoLock:10},
};
let S = load();
function load(){
  let s;
  try{ s = Object.assign(structuredClone(DEFAULT), JSON.parse(localStorage.getItem(KEY)) || {}); }
  catch(e){ s = structuredClone(DEFAULT); }
  // ข้อมูลเก่ายังไม่มี poseId: จับคู่จากชื่อท่า หรือตามลำดับเลเวล
  const order = ['blink','happy','wink','star','heart','fire','crown'];
  s.levels.forEach((l,i) => { if (!l.poseId){ const m = POSES.find(p => p.name === l.pose); l.poseId = m ? m.id : (order[i] || 'none'); } });
  if (s.conn.mode !== 'mock') s.conn.mode = 'ble';   // เดิมเป็น WiFi (ws/http) → เปลี่ยนเป็น Bluetooth
  return s;
}
/** ท่าที่ปลดล็อกแล้ว (เฉพาะท่าที่บอร์ดเล่นได้) */
function unlockedPoses(){
  const L = App.level();
  return [...new Set(levels().filter(x => x.lvl <= L.lvl).map(x => x.poseId).filter(id => PLAYABLE.includes(id)))];
}
/** เลเวลทั้งหมด เรียงตาม XP พร้อมเลข lvl */
function levels(){ return S.levels.map((l,i)=>({...l, lvl:i+1})); }
function sortLevels(){ S.levels.sort((a,b)=>a.xp-b.xp); if (S.levels.length) S.levels[0].xp = 0; }
function save(){ try{ localStorage.setItem(KEY, JSON.stringify(S)); }catch(e){ /* storage ใช้ไม่ได้ เก็บในหน่วยความจำแทน */ } }

const THEMES = [
  {id:'classic', name:'ตาการ์ตูนคลาสสิก', lvl:1},
  {id:'cat', name:'ตาแมว', lvl:1},
  {id:'cyborg', name:'ตาไซบอร์ก', lvl:1},
  {id:'heart', name:'ตาหัวใจ', lvl:5},
  {id:'ring', name:'เนตรวงแหวน 🔴', lvl:1},
];
const ANIMS = [
  {id:'look', name:'มองไปรอบๆ'}, {id:'blink', name:'กะพริบ'}, {id:'wiggle', name:'ตื่นเต้น'}, {id:'still', name:'นิ่ง'},
];
const IRIS = ['#3fa9f5','#2ecc71','#ff6b9a','#ffb020','#a066ff','#ff4040'];
// เลเวลเริ่มต้น (Admin แก้/เพิ่มได้ เก็บใน S.levels)

/* =====================================================================
   3) CORE LOGIC
   ===================================================================== */
const App = {
  stock(){ return S.prizes.reduce((a,p)=>a + Math.max(0, +p.qty||0), 0); },

  /** เรียกเมื่อมีเหรียญถูกป้อน (จากอุปกรณ์หรือโค้ดอื่น) */
  handleCoin(coinId){
    const c = S.coins.find(x => x.id === coinId);
    if (!c){ toast('ไม่รู้จักเหรียญรหัส ' + coinId + ' — เพิ่มได้ที่แท็บการเชื่อมต่อ'); this.pushProgress(); addLog('unknown', 'ไม่รู้จักเหรียญ ' + coinId, 0); renderAll(); return; }
    S.points += c.pts; S.xp += c.pts;
    addLog('coin', `${c.name} (${c.id})`, c.pts);
    Reaction.play('chew', 1800);
    this.dailyBonus();
    toast(`+${c.pts} แต้ม: ${c.name}`);
    // ครบเกณฑ์ → จ่ายอัตโนมัติ (อาจหลายลูกถ้าแต้มเกิน)
    while (S.points >= S.threshold && this.stock() > 0){
      S.points -= S.threshold;
      this.dispense('auto', false);
    }
    if (S.points >= S.threshold && this.stock() === 0) toast('แต้มครบแล้ว แต่ลูกกาชาปองหมด!');
    this.pushProgress();
    save(); renderAll(); this.pushLevel();
  },

  dailyBonus(){
    const d = dayKey(new Date());
    if (!S.bonusDays.includes(d)){
      S.bonusDays.push(d);
      const streak = calcStreak().day;
      S.xp += Math.min(streak, 7); // โบนัส streak สูงสุด 7 XP/วัน
    }
  },

  /** สั่ง Servo หมุน 180° จ่าย 1 ลูก */
  dispense(reason, noStock){
    if (!noStock && this.stock() === 0){ toast('ลูกกาชาปองหมด'); return null; }
    let prize = null;
    if (!noStock){
      // สุ่มตามจำนวนที่เหลือ
      let r = Math.random() * this.stock();
      for (const p of S.prizes){ r -= Math.max(0,+p.qty||0); if (r < 0){ prize = p; break; } }
      if (prize) prize.qty--;
    }
    Device.send('servo', {angle:180, reason, prize: prize ? prize.name : null});
    Reaction.play('reward', 4000);
    const label = {auto:'ครบแต้ม', mission:'ภารกิจพิเศษ', test:'ทดสอบ'}[reason] || reason;
    addLog('dispense', `จ่ายกาชาปอง (${label})` + (prize ? ` → ${prize.name}` : noStock ? ' · ไม่หักสต็อก' : ''), 0);
    $('lastPrize').textContent = prize ? `ล่าสุด: ${prize.name} 🎉` : 'ล่าสุด: ทดสอบ (ไม่หักสต็อก)';
    if (reason !== 'test') toast(prize ? `🎉 ได้รางวัล: ${prize.name}` : 'หมุน Servo แล้ว');
    this.checkStockAlert();
    save(); renderAll();
    return prize;
  },

  checkStockAlert(){
    const n = this.stock();
    if (n <= S.lowAt && 'Notification' in window && Notification.permission === 'granted'){
      new Notification('Monster Gacha', {body: n === 0 ? 'ลูกกาชาปองหมดแล้ว!' : `เหลือลูกกาชาปอง ${n} ลูก ถึงเวลาเติมแล้ว`});
    }
  },

  isSleeping(now = new Date()){
    if (!S.sleep.enabled) return false;
    const m = now.getHours()*60 + now.getMinutes();
    const [sh,sm] = S.sleep.start.split(':').map(Number), [eh,em] = S.sleep.end.split(':').map(Number);
    const s = sh*60+sm, e = eh*60+em;
    return s <= e ? (m >= s && m < e) : (m >= s || m < e);
  },

  level(){
    const all = levels(); let cur = all[0];
    for (const L of all) if (S.xp >= L.xp) cur = L;
    return cur;
  },

  pushLevel(force){
    const L = this.level();
    if (force || L.lvl !== this._lastLvl){
      if (this._lastLvl && L.lvl > this._lastLvl) toast(`⬆️ เลเวลอัป! Lv.${L.lvl} ${L.name} ปลดล็อก "${L.pose}"`);
      this._lastLvl = L.lvl;
      Device.send('level', {level:L.lvl, poses: unlockedPoses()});
    }
  },

  pushProgress(){ Device.send('progress', {points: S.points, threshold: S.threshold}); },

  pushAll(){
    Device.send('time', {epoch: Math.floor(Date.now()/1000)});   // ให้บอร์ดรู้เวลา (ใช้ตอนไม่มีเน็ต)
    this.pushProgress();
    Device.send('eyes', S.eyes);
    Device.send('sleep', S.sleep);
    Device.send('state', {sleeping: this.isSleeping(), mute: this.isSleeping() && S.sleep.mute});
    this._lastLvl = null; this.pushLevel();
  },

  onDeviceMessage(msg){
    if (msg.event === 'coin') this.handleCoin(String(msg.coin));
    else if (msg.event === 'servo_done') console.log('servo done');
  },
};
window.MonsterApp = App; // ให้โค้ดอื่นเรียกใช้ได้ เช่น MonsterApp.handleCoin('C1')

function addLog(type, text, pts){
  S.log.unshift({t: Date.now(), type, text, pts});
  if (S.log.length > 2000) S.log.length = 2000;
}
function dayKey(d){ return d.getFullYear()+'-'+String(d.getMonth()+1).padStart(2,'0')+'-'+String(d.getDate()).padStart(2,'0'); }
function weekKey(d){ const x = new Date(d); x.setHours(0,0,0,0); x.setDate(x.getDate() - ((x.getDay()+6)%7)); return dayKey(x); }

function calcStreak(){
  const days = new Set(S.log.filter(l=>l.type==='coin').map(l=>dayKey(new Date(l.t))));
  const weeks = new Set(S.log.filter(l=>l.type==='coin').map(l=>weekKey(new Date(l.t))));
  let day = 0, d = new Date();
  if (!days.has(dayKey(d))) d.setDate(d.getDate()-1); // ยังไม่ทำวันนี้ ไม่ถือว่าขาด
  while (days.has(dayKey(d))){ day++; d.setDate(d.getDate()-1); }
  let week = 0, w = new Date();
  if (!weeks.has(weekKey(w))) w.setDate(w.getDate()-7);
  while (weeks.has(weekKey(w))){ week++; w.setDate(w.getDate()-7); }
  // best
  const sorted = [...days].sort(); let best = 0, run = 0, prev = null;
  for (const k of sorted){
    const cur = new Date(k+'T00:00');
    run = (prev && (cur - prev) === 864e5) ? run+1 : 1;
    best = Math.max(best, run); prev = cur;
  }
  S.bestStreak = Math.max(S.bestStreak, best);
  return {day, week, days};
}

/* =====================================================================
   4) RENDER
   ===================================================================== */
const $ = id => document.getElementById(id);
function esc(s){ return String(s).replace(/[&<>"]/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c])); }
function toast(msg){ const t=$('toast'); t.textContent=msg; t.classList.add('show'); clearTimeout(t._h); t._h=setTimeout(()=>t.classList.remove('show'),2500); }
function setConn(cls, text){ $('connDot').className = 'dot ' + cls; $('connText').textContent = text; }

function renderGacha(){
  $('ptNow').textContent = S.points; $('ptNeed').textContent = S.threshold;
  $('ptBar').style.width = Math.min(100, S.points/S.threshold*100) + '%';
  $('threshold').value = S.threshold; $('lowAt').value = S.lowAt; $('capacity').value = S.capacity;
  const n = App.stock();
  $('stockNow').textContent = n;
  $('stockBar').style.width = Math.min(100, n/S.capacity*100) + '%';
  $('stockBar').style.background = n === 0 ? 'var(--bad)' : n <= S.lowAt ? 'var(--warn)' : 'var(--ok)';
  $('alertEmpty').classList.toggle('show', n === 0);
  $('alertLow').classList.toggle('show', n > 0 && n <= S.lowAt);
  $('alertLow').textContent = `⚠️ เหลือลูกกาชาปอง ${n} ลูก ถึงเวลาเติมลูกบอลแล้ว`;
  $('btnManual').disabled = n === 0 && !$('testNoStock').checked;
  if (!document.activeElement || !$('prizeBody').contains(document.activeElement)){
    $('prizeBody').innerHTML = S.prizes.map((p,i)=>`
      <tr><td><input data-pi="${i}" data-f="name" value="${esc(p.name)}"></td>
      <td><input data-pi="${i}" data-f="qty" type="number" min="0" value="${p.qty}"></td>
      <td><button class="btn bad" data-pdel="${i}">ลบ</button></td></tr>`).join('');
  }
  $('simCoins').innerHTML = S.coins.map(c=>`<button class="btn" data-sim="${esc(c.id)}">${esc(c.name)} +${c.pts}</button>`).join('');
}

function renderMonster(){
  const L = App.level();
  $('themeChips').innerHTML = THEMES.map(t=>{
    const locked = L.lvl < t.lvl;
    return `<span class="chip ${S.eyes.theme===t.id?'sel':''} ${locked?'lock':''}" data-theme="${t.id}" ${locked?'data-locked="1"':''}>${t.name}${locked?` 🔒Lv.${t.lvl}`:''}</span>`;
  }).join('');
  $('animChips').innerHTML = ANIMS.map(a=>`<span class="chip ${S.eyes.anim===a.id?'sel':''}" data-anim="${a.id}">${a.name}</span>`).join('');
  $('irisPresets').innerHTML = IRIS.map(c=>`<span class="chip" data-iris="${c}" style="background:${c};width:28px;height:28px;padding:0;border:2px solid ${S.eyes.iris===c?'#1f1b2e':'#fff'}"></span>`).join('');
  $('irisColor').value = S.eyes.iris;
  $('posePlay').innerHTML = PLAYABLE.map(id => `<span class="chip sel" data-pose="${id}">${esc(POSES.find(p=>p.id===id).name)}</span>`).join('');
  $('sleepOn').checked = S.sleep.enabled; $('sleepStart').value = S.sleep.start; $('sleepEnd').value = S.sleep.end; $('sleepMute').checked = S.sleep.mute;
  const sl = App.isSleeping();
  $('sleepState').textContent = !S.sleep.enabled ? 'ปิดอยู่ — มอนสเตอร์ตื่นตลอด'
    : sl ? `😴 ตอนนี้อยู่ในโหมดหลับ (ตื่น ${S.sleep.end})` : `😃 ตอนนี้ตื่นอยู่ (จะหลับ ${S.sleep.start})`;
  $('eyeStatus').textContent = sl ? 'โหมดหลับ — ตาปิด เสียงปิด' : `${THEMES.find(t=>t.id===S.eyes.theme).name} · ${ANIMS.find(a=>a.id===S.eyes.anim).name}`;
}

function renderProgress(){
  const st = calcStreak();
  $('dayStreak').textContent = st.day; $('weekStreak').textContent = st.week; $('bestStreak').textContent = S.bestStreak;
  // heatmap 28 days
  const counts = {};
  S.log.filter(l=>l.type==='coin').forEach(l=>{ const k=dayKey(new Date(l.t)); counts[k]=(counts[k]||0)+1; });
  let html = '';
  for (let i=27;i>=0;i--){
    const d = new Date(); d.setDate(d.getDate()-i); const c = counts[dayKey(d)]||0;
    const a = c ? Math.min(1, .3 + c*.15) : 0;
    html += `<div title="${dayKey(d)}: ${c} เหรียญ" style="${c?`background:rgba(124,77,255,${a})`:''}">${d.getDate()}</div>`;
  }
  $('heat').innerHTML = html;
  // level
  const L = App.level(), next = levels().find(x=>x.lvl===L.lvl+1);
  $('lvl').textContent = L.lvl; $('lvlName').textContent = L.name;
  $('xpBar').style.width = next ? ((S.xp-L.xp)/(next.xp-L.xp)*100)+'%' : '100%';
  $('xpText').textContent = next ? `${S.xp} XP · อีก ${next.xp-S.xp} XP ถึง Lv.${next.lvl} (ปลดล็อก "${next.pose}")` : `${S.xp} XP · เลเวลสูงสุดแล้ว!`;
  $('poseChips').innerHTML = levels().map(x=>`<span class="chip ${x.lvl<=L.lvl?'sel':'lock'}">${x.lvl<=L.lvl?'':'🔒 '}${x.pose}</span>`).join('');
  // log
  const f = $('logFilter').value;
  const rows = S.log.filter(l => f==='all' || l.type===f).slice(0,200);
  const icon = {coin:'🪙 ป้อนเหรียญ', dispense:'🎁 จ่ายรางวัล', unknown:'❓ ไม่รู้จัก', admin:'🛡️ Admin', refill:'🧺 เติมลูกบอล'};
  $('logBody').innerHTML = rows.length ? rows.map(l=>`<tr><td>${new Date(l.t).toLocaleString('th-TH')}</td><td>${icon[l.type]||l.type}</td><td>${esc(l.text)}</td><td>${l.pts?'+'+l.pts:''}</td></tr>`).join('')
    : `<tr><td colspan="4" class="muted">ยังไม่มีประวัติ</td></tr>`;
  const wk = Date.now() - 7*864e5;
  const coins7 = S.log.filter(l=>l.type==='coin' && l.t>=wk);
  const by = {}; coins7.forEach(l=>{ const n=l.text.replace(/ \(.*\)$/,''); by[n]=(by[n]||0)+1; });
  $('logSummary').textContent = `7 วันล่าสุด: ป้อนเหรียญ ${coins7.length} ครั้ง` + (coins7.length ? ' — ' + Object.entries(by).map(([k,v])=>`${k} ${v}`).join(', ') : '');
}

function renderSettings(){
  $('connMode').value = S.conn.mode;
  if (!$('coinBody').contains(document.activeElement)){
    $('coinBody').innerHTML = S.coins.map((c,i)=>`<tr>
      <td><input data-ci="${i}" data-f="id" value="${esc(c.id)}"></td>
      <td><input data-ci="${i}" data-f="name" value="${esc(c.name)}"></td>
      <td><input data-ci="${i}" data-f="pts" type="number" min="0" value="${c.pts}"></td>
      <td><button class="btn bad" data-cdel="${i}">×</button></td></tr>`).join('');
  }
}

function renderAll(){ renderGacha(); renderMonster(); renderProgress(); renderSettings(); renderAdmin(); lockUI(); }

/* =====================================================================
   5) EYE PREVIEW (จำลองจอ GC9A01)
   ===================================================================== */
// รีแอคชั่นที่กำลังเล่นอยู่บนภาพตัวอย่าง (เคี้ยว → ฉลอง)
const Reaction = {
  kind: null, until: 0, next: null,
  play(kind, ms){
    const now = performance.now();
    if (kind === 'reward' && this.kind === 'chew' && this.until > now){ this.next = {kind, ms}; return; } // ฉลองหลังเคี้ยวจบ
    this.kind = kind; this.until = now + ms; this.next = null;
  },
  current(t){
    if (this.until <= t && this.next){ const n = this.next; this.next = null; this.kind = n.kind; this.until = t + n.ms; }
    return this.until > t ? this.kind : null;
  }
};

function fillCircle(g, x, y, r, color){ g.fillStyle = color; g.beginPath(); g.arc(x, y, r, 0, Math.PI*2); g.fill(); }
function ring(g, r, color, w = 2){ g.strokeStyle = color; g.lineWidth = w; g.beginPath(); g.arc(120, 120, r, 0, Math.PI*2); g.stroke(); }
function sparkle(g, x, y, s, color){
  g.fillStyle = color; g.strokeStyle = color; g.lineWidth = 1.5;
  g.beginPath(); g.moveTo(x, y-s); g.lineTo(x, y+s); g.moveTo(x-s, y); g.lineTo(x+s, y); g.stroke();
  if (s >= 4){ const h = s/4;
    g.beginPath(); g.moveTo(x, y-s); g.lineTo(x+h, y); g.lineTo(x, y+s); g.lineTo(x-h, y); g.closePath(); g.fill();
    g.beginPath(); g.moveTo(x-s, y); g.lineTo(x, y-h); g.lineTo(x+s, y); g.lineTo(x, y+h); g.closePath(); g.fill(); }
}
function heart(g, cx, cy, s, color){
  fillCircle(g, cx - s/2, cy - s/3, s/2 + 1, color);
  fillCircle(g, cx + s/2, cy - s/3, s/2 + 1, color);
  g.beginPath(); g.moveTo(cx - s - 1, cy - s/4); g.lineTo(cx + s + 1, cy - s/4); g.lineTo(cx, cy + s); g.closePath(); g.fill();
}
function blush(g, x, y, w = 30, h = 13){ g.fillStyle = '#ff0080'; g.beginPath(); g.roundRect(x, y, w, h, h/2); g.fill(); }
function progressDots(g){
  const n = Math.min(10, S.threshold), sp = 16, x0 = 120 - ((n-1)*sp)/2;
  for (let i = 0; i < n; i++){
    if (i < S.points){ fillCircle(g, x0+i*sp, 204, 5, '#ffe000'); fillCircle(g, x0+i*sp-1, 203, 2, '#fff'); }
    else { g.strokeStyle = '#00a8f8'; g.lineWidth = 1; g.beginPath(); g.arc(x0+i*sp, 204, 5, 0, Math.PI*2); g.stroke(); }
  }
}

// วาดรีแอคชั่นให้ตรงกับโค้ดบอร์ด (routinemonster_web.ino หัวข้อ 5.6)
// ---- ท่าทาง 6 แบบ เปลี่ยนตามธีมตา (ตรงกับโค้ดบอร์ด หัวข้อ 5.7) ----
const PC = {pink:'#ff0080', cream:'#fffef0', orange:'#ff6000', flame:'#ff3400', yellow:'#ffe000', white:'#fff', black:'#000'};
function star(g, cx, cy, ro, ri, color){
  g.fillStyle = color; g.beginPath();
  for (let i = 0; i < 10; i++){ const a = -Math.PI/2 + i*Math.PI/5, r = i % 2 ? ri : ro, x = cx + Math.cos(a)*r, y = cy + Math.sin(a)*r; i ? g.lineTo(x, y) : g.moveTo(x, y); }
  g.closePath(); g.fill();
}
function arcDots(g, cx, cy, r, d0, d1, step, dot, color){ for (let d = d0; d <= d1; d += step){ const a = d*Math.PI/180; fillCircle(g, cx + Math.cos(a)*r, cy + Math.sin(a)*r, dot, color); } }
function line(g, x1, y1, x2, y2, color, w = 2){ g.strokeStyle = color; g.lineWidth = w; g.beginPath(); g.moveTo(x1, y1); g.lineTo(x2, y2); g.stroke(); }

// ---- เนตรวงแหวน (ตรงกับโค้ดบอร์ด) ----
const RR = {red:'#d60000', dark:'#780000', deep:'#500000'};
function tomoe(g, x, y, s, ang, color){
  for (let j = 10; j >= 1; j--){ const a = ang + j*0.25, d = s*(0.55 + j*0.1); fillCircle(g, x + Math.cos(a)*d, y + Math.sin(a)*d, Math.max(1, s*(1 - j/11)*0.75), color); }
  fillCircle(g, x, y, s, color);
}
function ringIris(g, cx, cy, r, spin){
  const grd = g.createRadialGradient(cx, cy, r*0.2, cx, cy, r); grd.addColorStop(0, '#b00000'); grd.addColorStop(0.5, RR.red); grd.addColorStop(1, '#c00000');
  g.fillStyle = grd; g.beginPath(); g.arc(cx, cy, r, 0, Math.PI*2); g.fill();
  g.strokeStyle = RR.dark; g.lineWidth = 2; g.beginPath(); g.arc(cx, cy, r-1, 0, Math.PI*2); g.stroke();
  const rr = r*0.6; g.strokeStyle = RR.deep; g.beginPath(); g.arc(cx, cy, rr, 0, Math.PI*2); g.stroke();
  fillCircle(g, cx, cy, r*0.22, '#000');
  for (let k = 0; k < 3; k++){ const a = spin + k*2.0944; tomoe(g, cx + Math.cos(a)*rr, cy + Math.sin(a)*rr, r*0.13, a + 2.0, '#000'); }
}
function lensPath(g, cx, cy, len, w, ang){
  const N = 28; g.save(); g.translate(cx, cy); g.rotate(ang); g.beginPath();
  for (let i = 0; i <= N; i++){ const u = -1 + 2*i/N; g.lineTo(u*len, w*(1-u*u)); }
  for (let i = N; i >= 0; i--){ const u = -1 + 2*i/N; g.lineTo(u*len, -w*(1-u*u)); }
  g.closePath(); g.restore();
}
function ringStar(g, cx, cy, r, ang){
  fillCircle(g, cx, cy, r, '#000');
  for (let k = 0; k < 3; k++){ lensPath(g, cx, cy, r*0.97, r*0.36, ang + k*Math.PI/3); g.fillStyle = RR.red; g.fill(); }
  g.strokeStyle = '#000'; g.lineWidth = 3;
  for (let k = 0; k < 3; k++){ lensPath(g, cx, cy, r*0.97, r*0.36, ang + k*Math.PI/3); g.stroke(); }
  const grd = g.createRadialGradient(cx, cy, 2, cx, cy, r*0.32); grd.addColorStop(0, '#5a0000'); grd.addColorStop(1, 'rgba(120,0,0,0)');
  g.fillStyle = grd; g.beginPath(); g.arc(cx, cy, r*0.32, 0, Math.PI*2); g.fill();
  fillCircle(g, cx, cy, r*0.13, '#000');
}

/** ตาลืมตามธีม (เหมือน drawEyeOpen บนบอร์ด) */
function themeOpenEye(g){
  const th = S.eyes.theme, iris = S.eyes.iris;
  if (th === 'ring'){ ring(g, 112, RR.deep, 1); ringIris(g, 120, 120, 90, performance.now()/670); fillCircle(g, 88, 84, 6, PC.white); return; }
  if (th === 'cyborg'){
    ring(g, 112, '#2a2a2a', 1); ring(g, 77, iris, 3);
    for (let k = 0; k < 8; k++){ const a = k*Math.PI/4; fillCircle(g, 120 + Math.cos(a)*58, 120 + Math.sin(a)*58, 6, iris); }
    ring(g, 37.5, iris, 2); fillCircle(g, 120, 120, 20, iris); fillCircle(g, 120, 120, 8, PC.white); return;
  }
  fillCircle(g, 120, 120, 88, PC.white);
  if (th === 'cat'){
    fillCircle(g, 120, 120, 62, iris); fillCircle(g, 120, 120, 40, '#ffffe0'); fillCircle(g, 120, 120, 34, iris);
    g.fillStyle = PC.black; g.beginPath(); g.roundRect(111, 68, 18, 104, 9); g.fill(); fillCircle(g, 96, 92, 8, PC.white);
  } else if (th === 'heart'){
    fillCircle(g, 98, 106, 27, iris); fillCircle(g, 142, 106, 27, iris);
    g.fillStyle = iris; g.beginPath(); g.moveTo(73, 114); g.lineTo(167, 114); g.lineTo(120, 170); g.fill(); fillCircle(g, 94, 98, 8, PC.white);
  } else {
    fillCircle(g, 120, 120, 46, iris); fillCircle(g, 120, 120, 22, PC.black); fillCircle(g, 102, 98, 12, PC.white);
  }
}
const themeIdx = () => ({cat:1, cyborg:2, heart:3, ring:4})[S.eyes.theme] || 0;
const poseLine = () => [PC.white, S.eyes.iris, S.eyes.iris, PC.pink, RR.red][themeIdx()];
function cheeks(g, y){
  const t = themeIdx(), iris = S.eyes.iris;
  if (t === 1){ for (let k = 0; k < 3; k++){ line(g, 18, y-8+k*9, 58, y-2+k*5, iris); line(g, 222, y-8+k*9, 182, y-2+k*5, iris); } }
  else if (t === 2){ g.fillStyle = iris; g.fillRect(26, y, 28, 5); g.fillRect(26, y+8, 18, 3); g.fillRect(186, y, 28, 5); g.fillRect(196, y+8, 18, 3); }
  else if (t === 3){ heart(g, 42, y+4, 11, PC.pink); heart(g, 198, y+4, 11, PC.pink); }
  else if (t === 4){ tomoe(g, 40, y+4, 7, 0.6, RR.red); tomoe(g, 200, y+4, 7, 2.5, RR.red); }
  else { blush(g, 26, y, 32, 13); blush(g, 182, y, 32, 13); }
}
function twinkle(g, x, y, size, color){
  const t = themeIdx();
  if (t === 4) tomoe(g, x, y, size*0.4 + 2, performance.now()/100, RR.red);
  else if (t === 3) heart(g, x, y, size*3/4 + 2, color === PC.yellow ? PC.yellow : PC.pink);
  else sparkle(g, x, y, size, t === 2 ? S.eyes.iris : color);
}
const poseInner = () => [PC.white, PC.cream, PC.black, PC.white, PC.black][themeIdx()];
function poseBg(g){
  const t = themeIdx(), iris = S.eyes.iris;
  if (t === 1){ fillCircle(g, 120, 120, 95, iris); fillCircle(g, 120, 120, 74, PC.cream); }
  else if (t === 2){ ring(g, 93, iris, 5); ring(g, 112, '#2a2a2a', 1); }
  else if (t === 4){ ring(g, 93, RR.red, 5); ring(g, 112, RR.deep, 1); }
  else fillCircle(g, 120, 120, 95, PC.white);
}
function shapeStar(g, ro, ri, color){ star(g, 120, 120, ro, ri, color); if (themeIdx() === 2) star(g, 120, 120, ro-9, ri-5, PC.black); }
function shapeHeart(g, s, color){ heart(g, 120, 118, s, color); if (themeIdx() === 2) heart(g, 120, 118, s-10, PC.black); }
function catSlit(g, h){ g.fillStyle = PC.black; g.beginPath(); g.roundRect(115, 120 - h/2, 10, h, 5); g.fill(); }

function drawPose(g, t, id, right){
  const f = Math.floor(t/200) % 2 === 0, th = themeIdx(), iris = S.eyes.iris;
  if (id === 'happy'){
    cheeks(g, 160); arcDots(g, 120, 150, 58, 200, 340, 4, 10, poseLine());
    if (th === 2){ line(g, 60, 156, 180, 156, iris, 1); line(g, 70, 160, 170, 160, iris, 1); }
    twinkle(g, 58, 62, f ? 10 : 5, PC.yellow); twinkle(g, 182, 62, f ? 5 : 10, '#00f8f8');
  } else if (id === 'wink'){
    if (!right){ arcDots(g, 120, 85, 58, 20, 160, 4, 8, poseLine()); cheeks(g, 170); }
    else { themeOpenEye(g); twinkle(g, 200, 44, f ? 11 : 6, PC.yellow); }
  } else if (id === 'star'){
    poseBg(g); fillCircle(g, 120, 120, 72, poseInner());
    shapeStar(g, f ? 66 : 54, f ? 28 : 23, th === 2 ? iris : th === 3 ? PC.pink : th === 4 ? RR.red : PC.yellow);
    if (th === 0 || th === 3) star(g, 120, 120, f ? 30 : 24, f ? 13 : 10, th === 3 ? PC.white : '#ffa500');
    if (th === 1) catSlit(g, f ? 40 : 30);
    if (th === 2) fillCircle(g, 120, 120, f ? 8 : 5, PC.white);
    if (th === 4){ g.strokeStyle = '#000'; g.lineWidth = 2; g.beginPath(); g.arc(120, 120, 30, 0, Math.PI*2); g.stroke(); fillCircle(g, 120, 120, 11, '#000');
      for (let k = 0; k < 3; k++){ const a = t/170 + k*2.0944; tomoe(g, 120 + Math.cos(a)*30, 120 + Math.sin(a)*30, 5, a + 2, '#000'); } }
    if (th !== 2 && th !== 4) fillCircle(g, 100, 96, 6, PC.white);
  } else if (id === 'heart'){
    poseBg(g); fillCircle(g, 120, 120, 80, poseInner());
    const s = f ? 52 : 44;
    shapeHeart(g, s, th === 2 ? iris : th === 4 ? RR.red : PC.pink);
    if (th === 3) heart(g, 120, 118, s/2, iris);
    if (th === 1) catSlit(g, s);
    if (th === 4){ fillCircle(g, 120, 112, 9, '#000'); for (let k = 0; k < 3; k++){ const a = t/170 + k*2.0944; tomoe(g, 120 + Math.cos(a)*24, 112 + Math.sin(a)*24, 4, a + 2, '#000'); } }
    if (th !== 2 && th !== 4) fillCircle(g, 98, 96, 7, PC.white);
  } else if (id === 'fire'){
    const outer = th === 2 ? iris : th === 4 ? RR.red : PC.flame, inner = th === 2 ? PC.white : th === 4 ? PC.black : PC.yellow, h = [45, 70, 85, 70, 45];
    for (let i = 0; i < 5; i++){
      const x = 64 + i*28, hh = h[i] + ((i % 2) === (f ? 1 : 0) ? 12 : -8);
      g.fillStyle = outer; g.beginPath(); g.moveTo(x-18, 102); g.lineTo(x+18, 102); g.lineTo(x + (f ? 4 : -4), 102 - hh); g.fill();
      g.fillStyle = inner; g.beginPath(); g.moveTo(x-10, 102); g.lineTo(x+10, 102); g.lineTo(x + (f ? -3 : 3), 102 - hh*2/3); g.fill();
    }
    if (th === 1){ fillCircle(g, 120, 145, 52, iris); fillCircle(g, 120, 145, 38, PC.orange); fillCircle(g, 120, 145, 22, PC.yellow); g.fillStyle = PC.black; g.beginPath(); g.roundRect(114, 113, 12, 64, 6); g.fill(); }
    else if (th === 2){ fillCircle(g, 120, 145, 52, PC.black); g.strokeStyle = iris; g.lineWidth = 5; g.beginPath(); g.arc(120, 145, 50, 0, Math.PI*2); g.stroke(); g.strokeStyle = PC.white; g.lineWidth = 1; g.beginPath(); g.arc(120, 145, 32, 0, Math.PI*2); g.stroke(); fillCircle(g, 120, 145, f ? 16 : 11, iris); }
    else if (th === 4){ fillCircle(g, 120, 145, 54, PC.black); ringIris(g, 120, 145, 52, t/125); }
    else if (th === 3){ fillCircle(g, 120, 145, 52, PC.orange); heart(g, 120, 148, 28, PC.yellow); heart(g, 120, 148, 12, PC.pink); }
    else { fillCircle(g, 120, 145, 52, PC.orange); fillCircle(g, 120, 145, 32, PC.yellow); fillCircle(g, 120, 145, 13, PC.black); }
    if (th !== 2 && th !== 4) fillCircle(g, 104, 128, 6, PC.white);
  } else if (id === 'crown'){
    themeOpenEye(g);
    const c = th === 2 ? (f ? iris : PC.white) : (f ? PC.yellow : '#ffff80'); g.fillStyle = c;
    [[75,97,80,10],[103,137,120,4],[143,165,160,10]].forEach(([a,b,tx,ty]) => { g.beginPath(); g.moveTo(a,42); g.lineTo(b,42); g.lineTo(tx,ty); g.fill(); });
    g.fillRect(75, 40, 91, 14);
    if (th === 3){ heart(g, 80, 12, 5, f ? PC.pink : PC.white); heart(g, 120, 7, 6, f ? PC.white : PC.pink); heart(g, 160, 12, 5, f ? PC.pink : PC.white); heart(g, 120, 48, 5, PC.pink); }
    else {
      const g1 = th === 1 ? iris : th === 4 ? RR.red : (f ? '#ff0000' : '#00f8f8'), g2 = (th === 1 || th === 4) ? (f ? PC.white : (th === 4 ? RR.red : iris)) : (f ? '#00f8f8' : '#f800f8');
      fillCircle(g, 80, 10, 4, g1); fillCircle(g, 120, 4, 5, g2); fillCircle(g, 160, 10, 4, g1);
      const b = (th === 2 || th === 4) ? PC.black : null;
      fillCircle(g, 98, 47, 3, b || '#f800f8'); fillCircle(g, 120, 47, 3, b || '#ff0000'); fillCircle(g, 142, 47, 3, b || '#f800f8');
    }
  }
}

function drawReaction(g, t, kind, theme, iris, right){
  g.fillStyle = '#000'; g.fillRect(0, 0, 240, 240);
  if (kind.startsWith('pose:')){ drawPose(g, t, kind.slice(5), right); return; }
  const f = kind === 'chew' ? Math.floor(t/250) % 2 === 0 : Math.floor(t/130) % 2 === 0;
  const Y = '#ffe000', C = '#00f8f8', M = '#f800f8', Wt = '#fff';

  if (theme === 'ring'){
    if (kind === 'chew'){
      blush(g, 22, 158, 28, 11); blush(g, 190, 158, 28, 11);
      ringIris(g, 120, 100, f ? 76 : 70, t/125);          // ลูกน้ำหมุนเร็ว ม่านตาเต้น
      progressDots(g);
    } else {
      ringStar(g, 120, 120, 100, t/250);                  // เปลี่ยนร่างเป็นกลีบดาว
      ring(g, 107, f ? RR.red : Wt, 3); ring(g, 113, f ? Wt : RR.red, 3);
    }
  } else if (theme === 'cat'){
    if (kind === 'chew'){
      blush(g, 28, 158, 30, 12); blush(g, 182, 158, 30, 12);
      const dy = f ? 0 : -6;
      for (let i = 0; i <= 20; i++){ fillCircle(g, 60+i*3, 140+dy-i*2.5, 9, iris); fillCircle(g, 180-i*3, 140+dy-i*2.5, 9, iris); }
      sparkle(g, 50, 58, f ? 9 : 4, Y); sparkle(g, 190, 58, f ? 4 : 9, Wt);
      progressDots(g);
    } else {
      fillCircle(g, 120, 120, 95, iris); fillCircle(g, 120, 120, 64, '#000');
      fillCircle(g, 92, 88, 16, Wt); fillCircle(g, 152, 152, 8, Wt);
      ring(g, 116.5, f ? Y : iris, 2); ring(g, 111.5, f ? iris : Y, 2);
      sparkle(g, 136, 116, f ? 15 : 8, f ? Wt : Y);
    }
  } else if (theme === 'cyborg'){
    if (kind === 'chew'){
      ring(g, 112, '#2a2a2a', 1); ring(g, 77, iris, 3);
      for (let k = 0; k < 8; k++){
        const a = k * Math.PI/4, lit = (k % 2 === 0) === f;
        g.globalAlpha = lit ? 1 : .25; fillCircle(g, 120 + Math.cos(a)*58, 120 + Math.sin(a)*58, 7, iris); g.globalAlpha = 1;
      }
      fillCircle(g, 120, 120, f ? 28 : 16, iris); fillCircle(g, 120, 120, 6, Wt);
      progressDots(g);
    } else {
      g.strokeStyle = iris; g.lineWidth = 1;
      g.beginPath(); g.moveTo(20, 120); g.lineTo(220, 120); g.moveTo(120, 20); g.lineTo(120, 220); g.stroke();
      ring(g, 88, iris, 1); ring(g, 60, iris, 1);
      ring(g, 101.5, f ? iris : Wt, 4); ring(g, 109, f ? Wt : iris, 3);
      fillCircle(g, 120, 120, 32, '#000'); fillCircle(g, 120, 120, f ? 30 : 18, f ? Wt : iris);
    }
  } else if (theme === 'heart'){
    if (kind === 'chew'){
      blush(g, 16, 150, 30, 12); blush(g, 194, 150, 30, 12);
      const s = f ? 58 : 46; heart(g, 120, 105, s, iris); fillCircle(g, 120 - s/2, 105 - s/2, s/7, Wt);
      progressDots(g);
    } else {
      heart(g, 120, 110, 70, iris); fillCircle(g, 88, 80, 10, Wt);
      for (let k = 0; k < 12; k++){
        const a = k * Math.PI/6 - Math.PI/2;
        if ((k % 2 === 0) === f) heart(g, 120 + Math.cos(a)*100, 122 + Math.sin(a)*100, 9, (k % 4 < 2) ? Y : '#ff0080');
      }
    }
  } else { // classic
    if (kind === 'chew'){
      ring(g, 114, '#0066c8', 1); ring(g, 112, '#00a8f8', 1);
      blush(g, 34, 108, 32, 15); blush(g, 174, 108, 32, 15);
      for (let d = 25; d <= 155; d += 3){ const r = d*Math.PI/180; fillCircle(g, 120+Math.cos(r)*54, 92+Math.sin(r)*54, 13, Y); }
      for (let d = 25; d <= 155; d += 3){ const r = d*Math.PI/180; fillCircle(g, 120+Math.cos(r)*54, 92+Math.sin(r)*54, 7, Wt); }
      sparkle(g, 72, 52, f ? 11 : 6, f ? Y : Wt); sparkle(g, 168, 52, f ? 6 : 11, f ? C : Y); sparkle(g, 120, 176, f ? 11 : 6, f ? Wt : C);
      progressDots(g);
    } else {
      blush(g, 16, 136, 30, 14); blush(g, 194, 136, 30, 14);
      fillCircle(g, 120, 120, 95, Wt); fillCircle(g, 120, 120, 67, '#0078f8'); fillCircle(g, 120, 120, 58, '#00dcf8');
      fillCircle(g, 120, 132, 46, '#50f8f8'); fillCircle(g, 120, 120, 44, '#000');
      fillCircle(g, 80, 80, 11, Wt); fillCircle(g, 156, 156, 6, Wt);
      ring(g, 116.5, f ? M : Y, 2); ring(g, 113, f ? Y : C, 1); ring(g, 110, f ? C : M, 1);
      sparkle(g, 120, 120, f ? 32 : 22, f ? Y : Wt); sparkle(g, 120, 120, f ? 16 : 11, f ? Wt : C);
      sparkle(g, 99, 103, f ? 6 : 9, f ? C : Y); sparkle(g, 141, 137, f ? 6 : 9, f ? C : Y);
    }
  }
}

function drawEye(cv, t, mirror){
  const g = cv.getContext('2d'), W = 240, c = 120;
  g.clearRect(0,0,W,W);
  const sleeping = App.isSleeping(), {theme, anim, iris} = S.eyes;
  let dx = 0, dy = 0, open = 1;
  if (anim === 'look'){ dx = Math.sin(t/900)*28; dy = Math.sin(t/1400)*10; }
  if (anim === 'wiggle'){ dx = Math.sin(t/90)*6; dy = Math.cos(t/110)*4; }
  if (anim !== 'still'){ const ph = (t % 3800); if (ph < 160) open = Math.abs(1 - ph/80); }
  if (anim === 'blink'){ const ph = (t % 1600); if (ph < 200) open = Math.abs(1 - ph/100); }
  if (mirror) dx = dx; // ตาทั้งสองมองทางเดียวกัน

  const react = Reaction.current(t);
  if (react){ drawReaction(g, t, react, theme, iris, mirror); return; }

  if (sleeping){
    g.fillStyle = '#0b0b14'; g.fillRect(0,0,W,W);
    g.strokeStyle = '#8a8aa8'; g.lineWidth = 8; g.lineCap = 'round';
    g.beginPath(); g.arc(c, 105, 60, .15*Math.PI, .85*Math.PI); g.stroke();
    g.fillStyle = '#8a8aa8'; g.font = 'bold 26px sans-serif';
    const z = (t/600)%3; g.globalAlpha = .4 + .2*z; g.fillText('z', 160 + z*8, 70 - z*12); g.globalAlpha = 1;
    return;
  }

  // sclera
  g.fillStyle = theme === 'cyborg' ? '#0a1418' : theme === 'ring' ? '#000' : '#fff';
  g.beginPath(); g.arc(c,c,118,0,Math.PI*2); g.fill();

  const ix = c+dx, iy = c+dy;
  if (theme === 'classic'){
    g.fillStyle = iris; g.beginPath(); g.arc(ix,iy,62,0,Math.PI*2); g.fill();
    g.fillStyle = '#111'; g.beginPath(); g.arc(ix,iy,32,0,Math.PI*2); g.fill();
    g.fillStyle = '#fff'; g.beginPath(); g.arc(ix-22,iy-24,14,0,Math.PI*2); g.fill();
    g.beginPath(); g.arc(ix+18,iy+16,6,0,Math.PI*2); g.fill();
  } else if (theme === 'cat'){
    const grd = g.createRadialGradient(ix,iy,10,ix,iy,80); grd.addColorStop(0,'#fff6b0'); grd.addColorStop(1,iris);
    g.fillStyle = grd; g.beginPath(); g.arc(ix,iy,80,0,Math.PI*2); g.fill();
    g.fillStyle = '#111'; g.beginPath(); g.ellipse(ix,iy,12 + (anim==='wiggle'?10:0),62,0,0,Math.PI*2); g.fill();
    g.fillStyle = 'rgba(255,255,255,.85)'; g.beginPath(); g.arc(ix-28,iy-32,9,0,Math.PI*2); g.fill();
  } else if (theme === 'cyborg'){
    g.strokeStyle = iris; g.shadowColor = iris; g.shadowBlur = 18;
    g.lineWidth = 6; g.beginPath(); g.arc(ix,iy,70,0,Math.PI*2); g.stroke();
    g.lineWidth = 10;
    for (let k=0;k<6;k++){ const a = t/700 + k*Math.PI/3; g.beginPath(); g.arc(ix,iy,52,a,a+.6); g.stroke(); }
    g.fillStyle = iris; g.beginPath(); g.arc(ix,iy,20,0,Math.PI*2); g.fill();
    g.shadowBlur = 0;
    g.strokeStyle = 'rgba(255,255,255,.15)'; g.lineWidth = 1;
    for (let y=10;y<W;y+=8){ g.beginPath(); g.moveTo(0,y); g.lineTo(W,y); g.stroke(); }
  } else if (theme === 'ring'){
    g.strokeStyle = RR.deep; g.lineWidth = 2; g.beginPath(); g.arc(c, c, 114, 0, Math.PI*2); g.stroke();
    ringIris(g, ix, iy, 90, t/(anim === 'wiggle' ? 150 : 650));
    fillCircle(g, ix-32, iy-36, 6, 'rgba(255,255,255,.85)');
  } else if (theme === 'heart'){
    const s = 1 + Math.sin(t/200)*.06;
    g.save(); g.translate(ix,iy); g.scale(s*3.2,s*3.2); g.fillStyle = iris;
    g.beginPath(); g.moveTo(0,8); g.bezierCurveTo(-22,-6,-12,-24,0,-12); g.bezierCurveTo(12,-24,22,-6,0,8); g.fill(); g.restore();
    g.fillStyle = 'rgba(255,255,255,.8)'; g.beginPath(); g.arc(ix-24,iy-30,8,0,Math.PI*2); g.fill();
  }
  // eyelids (blink)
  if (open < 1){
    const h = (1-open) * 120;
    g.fillStyle = (theme === 'cyborg' || theme === 'ring') ? '#000' : '#2a1f3d';
    g.fillRect(0,0,W,h); g.fillRect(0,W-h,W,h);
  }
}
function eyeLoop(t){
  // ตอนว่าง สุ่มเล่นท่าทุก 8–15 วินาที (เหมือนบนหุ่น)
  if (!Reaction.current(t) && !App.isSleeping()){
    if (!eyeLoop.next) eyeLoop.next = t + 10000;
    if (t >= eyeLoop.next){
      Reaction.play('pose:' + PLAYABLE[Math.floor(Math.random()*PLAYABLE.length)], 2400); // สุ่มจากทั้ง 6 ท่า
      eyeLoop.next = t + 8000 + Math.random()*7000;
    }
  }
  drawEye($('eyeL'), t, false); drawEye($('eyeR'), t, true); requestAnimationFrame(eyeLoop);
}

/* =====================================================================
   6) EVENTS
   ===================================================================== */
document.querySelectorAll('nav button').forEach(b => b.onclick = () => switchTab(b.dataset.tab));

const num = (v,min) => Math.max(min, parseInt(v)||min);
$('threshold').onchange = e => { S.threshold = num(e.target.value,1); save(); renderAll(); App.pushProgress(); };
$('lowAt').onchange = e => { S.lowAt = num(e.target.value,0); save(); renderAll(); };
$('capacity').onchange = e => { S.capacity = num(e.target.value,1); save(); renderAll(); };
$('testNoStock').onchange = renderGacha;
$('manualReason').onchange = e => { $('testNoStock').checked = e.target.value === 'test'; renderGacha(); };

$('simCoins').onclick = e => { const id = e.target.dataset.sim; if (id) App.handleCoin(id); };
$('btnManual').onclick = () => {
  const reason = $('manualReason').value, noStock = $('testNoStock').checked;
  App.dispense(reason, noStock);
  if (reason === 'test') toast('🔧 สั่ง Servo หมุน 180° (ทดสอบ)');
};

$('prizeBody').addEventListener('change', e => {
  const i = e.target.dataset.pi; if (i === undefined) return;
  const f = e.target.dataset.f;
  S.prizes[i][f] = f === 'qty' ? num(e.target.value,0) : e.target.value;
  save(); e.target.blur(); renderAll();
});
$('prizeBody').addEventListener('click', e => {
  const i = e.target.dataset.pdel; if (i === undefined) return;
  S.prizes.splice(+i,1); save(); renderAll();
});
$('btnAddPrize').onclick = () => { S.prizes.push({name:'รางวัลใหม่', qty:1}); save(); renderAll(); };
$('btnRefill').onclick = () => {
  const missing = S.capacity - App.stock();
  if (missing <= 0 || !S.prizes.length){ toast('โหลเต็มแล้ว'); return; }
  for (let k=0;k<missing;k++) S.prizes[k % S.prizes.length].qty++;
  addLog('refill', `เติมลูกบอล +${missing}`, 0);
  save(); renderAll(); toast(`เติมลูกบอลแล้ว +${missing} ลูก`);
};

$('themeChips').onclick = e => {
  const el = e.target.closest('[data-theme]'); if (!el) return;
  if (el.dataset.locked){ toast('ยังไม่ปลดล็อก — เพิ่มเลเวลก่อนนะ'); return; }
  S.eyes.theme = el.dataset.theme; save(); renderMonster(); Device.send('eyes', S.eyes);
  Reaction.play('chew', 1800); Reaction.play('reward', 2600); // โชว์รีแอคชั่นของธีมนี้
};
$('btnPrevChew').onclick = () => Reaction.play('chew', 2500);
$('btnPrevReward').onclick = () => Reaction.play('reward', 4000);
$('posePlay').onclick = e => {
  const el = e.target.closest('[data-pose]'); if (!el || !Admin.isAdmin()) return;
  Reaction.play('pose:' + el.dataset.pose, 2400);
  Device.send('pose', {id: el.dataset.pose});   // ให้หุ่นทำท่าด้วย
};
$('animChips').onclick = e => { const el = e.target.closest('[data-anim]'); if (!el) return; S.eyes.anim = el.dataset.anim; save(); renderMonster(); Device.send('eyes', S.eyes); };
$('irisPresets').onclick = e => { const el = e.target.closest('[data-iris]'); if (!el) return; S.eyes.iris = el.dataset.iris; save(); renderMonster(); Device.send('eyes', S.eyes); };
$('irisColor').onchange = e => { S.eyes.iris = e.target.value; save(); renderMonster(); Device.send('eyes', S.eyes); };

['sleepOn','sleepStart','sleepEnd','sleepMute'].forEach(id => $(id).onchange = () => {
  S.sleep = {enabled:$('sleepOn').checked, start:$('sleepStart').value, end:$('sleepEnd').value, mute:$('sleepMute').checked};
  save(); renderMonster(); Device.send('sleep', S.sleep); syncSleepState(true);
});
let lastSleep = null;
function syncSleepState(force){
  const sl = App.isSleeping();
  if (force || sl !== lastSleep){
    lastSleep = sl;
    Device.send('state', {sleeping: sl, mute: sl && S.sleep.mute});
    renderMonster();
  }
}

$('logFilter').onchange = renderProgress;
$('btnClearLog').onclick = () => { if (confirm('ล้างประวัติทั้งหมด? (Streak จะถูกคำนวณใหม่)')){ S.log = []; save(); renderAll(); } };
$('btnCsv').onclick = () => {
  const lines = [['datetime','type','detail','points'], ...S.log.map(l=>[new Date(l.t).toISOString(), l.type, l.text, l.pts])];
  const csv = '﻿' + lines.map(r=>r.map(v=>`"${String(v).replace(/"/g,'""')}"`).join(',')).join('\n');
  download('activity-log.csv', csv, 'text/csv');
};

$('btnConnect').onclick = () => {
  S.conn = {mode:$('connMode').value}; save();
  Device.connect(S.conn.mode, true);
};
$('coinBody').addEventListener('change', e => {
  const i = e.target.dataset.ci; if (i === undefined) return;
  const f = e.target.dataset.f;
  S.coins[i][f] = f === 'pts' ? num(e.target.value,0) : e.target.value.trim();
  save(); e.target.blur(); renderAll();
});
$('coinBody').addEventListener('click', e => { const i = e.target.dataset.cdel; if (i === undefined) return; S.coins.splice(+i,1); save(); renderAll(); });
$('btnAddCoin').onclick = () => { S.coins.push({id:'C'+(S.coins.length+1), name:'กิจวัตรใหม่', pts:1}); save(); renderAll(); };
$('btnExport').onclick = () => download('monster-backup.json', JSON.stringify(S,null,2), 'application/json');
$('btnReset').onclick = () => { if (confirm('รีเซ็ตข้อมูลทั้งหมดกลับค่าเริ่มต้น?')){ try{ localStorage.removeItem(KEY); }catch(e){} S = structuredClone(DEFAULT); renderAll(); } };

/* =====================================================================
   6.5) ADMIN — รหัสผ่าน ล็อก/ปลดล็อก และเครื่องมือ Admin
   หมายเหตุ: รหัสเก็บเป็นค่า hash ในเบราว์เซอร์ กันเด็กกดแก้ได้
   แต่ไม่ใช่ระบบความปลอดภัยระดับเซิร์ฟเวอร์
   ===================================================================== */
const Admin = {
  unlocked: false, timer: null, fails: 0, blockedUntil: 0,
  hasPassword(){ return !!(S.admin && S.admin.hash); },
  isAdmin(){ return this.unlocked || !this.hasPassword(); },

  async hash(pw, salt, algo){
    const data = new TextEncoder().encode(salt + ':' + pw);
    if (algo !== 'djb2' && window.crypto && crypto.subtle){
      const b = await crypto.subtle.digest('SHA-256', data);
      return 'sha256:' + [...new Uint8Array(b)].map(x=>x.toString(16).padStart(2,'0')).join('');
    }
    let h = 5381; for (const x of data) h = ((h * 33) ^ x) >>> 0;   // สำรองเมื่อเบราว์เซอร์ไม่มี crypto.subtle
    return 'djb2:' + h.toString(16);
  },
  async setPassword(pw){
    const salt = Math.random().toString(36).slice(2) + Date.now().toString(36);
    S.admin = {...S.admin, salt, hash: await this.hash(pw, salt)};
    save();
  },
  async check(pw){
    const algo = S.admin.hash.startsWith('djb2:') ? 'djb2' : 'sha256';
    return (await this.hash(pw, S.admin.salt, algo)) === S.admin.hash;
  },
  unlock(){
    this.unlocked = true; this.fails = 0;
    try{ sessionStorage.setItem('mgAdminAt', String(Date.now())); }catch(e){}
    this.touch(); applyLock();
  },
  lock(){
    this.unlocked = false; clearTimeout(this.timer);
    try{ sessionStorage.removeItem('mgAdminAt'); }catch(e){}
    applyLock();
  },
  touch(){
    if (!this.unlocked) return;
    try{ sessionStorage.setItem('mgAdminAt', String(Date.now())); }catch(e){}
    clearTimeout(this.timer);
    const min = +S.admin.autoLock;
    if (min > 0) this.timer = setTimeout(() => { this.lock(); toast('🔒 ล็อก Admin อัตโนมัติแล้ว'); }, min * 60000);
  },
  restoreSession(){
    // รีเฟรชหน้าแล้วยังเป็น Admin อยู่ ถ้ายังไม่เกินเวลาล็อกอัตโนมัติ
    let at = 0; try{ at = +sessionStorage.getItem('mgAdminAt') || 0; }catch(e){}
    const min = +S.admin.autoLock;
    if (at && this.hasPassword() && (min === 0 || Date.now() - at < min * 60000)){ this.unlocked = true; this.touch(); }
  },
};

function switchTab(name){
  document.querySelectorAll('nav button').forEach(x=>x.classList.toggle('active', x.dataset.tab===name));
  document.querySelectorAll('.tab').forEach(x=>x.classList.toggle('active', x.id==='tab-'+name));
}

/** ซ่อน/ปิดการแก้ไขตามสถานะ (เรียกท้าย renderAll ทุกครั้ง) */
function lockUI(){
  const locked = !Admin.isAdmin();
  document.body.classList.toggle('locked', locked);
  document.querySelectorAll('.admin-edit input, .admin-edit select, .admin-edit button, .admin-edit textarea')
    .forEach(el => { el.disabled = locked; });
  $('btnLock').textContent = locked ? '🔒 โหมดเด็ก · Admin' : (Admin.hasPassword() ? '🔓 Admin · ล็อก' : '⚠️ ตั้งรหัส Admin');
  $('noPwBanner').classList.toggle('show', !Admin.hasPassword());
  $('admPwSub').textContent = Admin.hasPassword() ? 'ตั้งรหัสแล้ว · เปลี่ยนรหัสได้ที่นี่' : 'ยังไม่มีรหัส · ตั้งเพื่อล็อกไม่ให้เด็กแก้ค่า';
  if (locked){
    const active = document.querySelector('nav button.active');
    if (active && active.classList.contains('admin-only')) switchTab('gacha');
  }
}
function applyLock(){ renderAll(); }

function renderAdmin(){
  $('admPts').textContent = S.points; $('admPtsNeed').textContent = S.threshold;
  const all = levels(), L = App.level(), next = all[L.lvl];
  $('admLvl').textContent = L.lvl; $('admLvlName').textContent = L.name;
  $('admXp').textContent = `${S.xp} XP` + (next ? ` · Lv.${next.lvl} ต้องใช้ ${next.xp} XP` : ' · เลเวลสูงสุดแล้ว');
  $('admLvlUp').disabled = !next; $('admLvlDown').disabled = L.lvl <= 1;
  $('admAuto').value = String(S.admin.autoLock);
  if (!$('levelBody').contains(document.activeElement)){
    $('levelBody').innerHTML = all.map((l,i)=>`<tr${l.lvl===L.lvl?' style="background:var(--pri-soft)"':''}>
      <td><b>${l.lvl}</b></td>
      <td><input data-li="${i}" data-f="name" value="${esc(l.name)}"></td>
      <td><input data-li="${i}" data-f="xp" type="number" min="0" value="${l.xp}" ${i===0?'disabled title="เลเวล 1 เริ่มที่ 0 XP เสมอ"':''}></td>
      <td><input data-li="${i}" data-f="pose" value="${esc(l.pose)}"></td>
      <td><select data-li="${i}" data-f="poseId">${POSES.map(p => `<option value="${p.id}"${p.id===l.poseId?' selected':''}>${esc(p.name)}</option>`).join('')}</select></td>
      <td>${all.length>1 && i>0 ? `<button class="btn bad" data-ldel="${i}">ลบ</button>` : ''}</td></tr>`).join('');
  }
}

function adminLog(text){ addLog('admin', text, 0); }

function setPoints(n, why){
  S.points = Math.max(0, Math.floor(n));
  adminLog(`${why} → แต้มเป็น ${S.points}`);
  while (S.points >= S.threshold && App.stock() > 0){ S.points -= S.threshold; App.dispense('auto', false); }
  App.pushProgress(); save(); renderAll();
}
function setXp(n, why){
  S.xp = Math.max(0, Math.floor(n));
  adminLog(`${why} → ${S.xp} XP (Lv.${App.level().lvl})`);
  save(); renderAll(); App.pushLevel();
}

// ---- ปุ่มและช่องต่างๆ ----
$('btnLock').onclick = () => {
  if (!Admin.hasPassword()){ switchTab('admin'); $('admPw1').focus(); return; }
  if (Admin.unlocked){ Admin.lock(); toast('🔒 ล็อกแล้ว — โหมดเด็ก'); return; }
  $('pwInput').value = ''; $('pwErr').textContent = '';
  $('pwModal').classList.add('show'); setTimeout(()=>$('pwInput').focus(), 50);
};
$('pwCancel').onclick = () => $('pwModal').classList.remove('show');
$('pwModal').onclick = e => { if (e.target === $('pwModal')) $('pwModal').classList.remove('show'); };
$('pwOk').onclick = async () => {
  if (Date.now() < Admin.blockedUntil){ $('pwErr').textContent = `ใส่ผิดหลายครั้ง รออีก ${Math.ceil((Admin.blockedUntil-Date.now())/1000)} วินาที`; return; }
  if (await Admin.check($('pwInput').value)){
    $('pwModal').classList.remove('show'); Admin.unlock(); toast('🔓 เข้าสู่โหมด Admin แล้ว');
  } else {
    Admin.fails++;
    if (Admin.fails >= 5){ Admin.blockedUntil = Date.now() + 30000; Admin.fails = 0; }
    $('pwErr').textContent = 'รหัสไม่ถูกต้อง'; $('pwInput').select();
  }
};
$('pwInput').onkeydown = e => { if (e.key === 'Enter') $('pwOk').click(); if (e.key === 'Escape') $('pwCancel').click(); };

$('admPwBtn').onclick = async () => {
  const a = $('admPw1').value, b = $('admPw2').value;
  if (a.length < 4){ toast('รหัสต้องมีอย่างน้อย 4 ตัว'); return; }
  if (a !== b){ toast('รหัสสองช่องไม่ตรงกัน'); return; }
  const first = !Admin.hasPassword();
  await Admin.setPassword(a);
  $('admPw1').value = $('admPw2').value = '';
  adminLog(first ? 'ตั้งรหัส Admin' : 'เปลี่ยนรหัส Admin');
  Admin.unlock();
  toast(first ? '✅ ตั้งรหัสแล้ว · กด 🔓 มุมขวาบนเพื่อล็อก' : '✅ เปลี่ยนรหัสแล้ว');
};
$('admAuto').onchange = e => { S.admin.autoLock = +e.target.value; save(); Admin.touch(); };
$('admLockNow').onclick = () => {
  if (!Admin.hasPassword()){ toast('ตั้งรหัสก่อนจึงจะล็อกได้'); return; }
  Admin.lock(); toast('🔒 ล็อกแล้ว — โหมดเด็ก');
};

$('admPtsBtns').onclick = e => { const d = +e.target.dataset.pts; if (d) setPoints(S.points + d, `Admin ${d>0?'+':''}${d} แต้ม`); };
$('admPtsBtn').onclick = () => { const v = $('admPtsSet').value; if (v !== '') setPoints(+v, 'Admin ตั้งแต้ม'); $('admPtsSet').value = ''; };
$('admXpBtns').onclick = e => { const d = +e.target.dataset.xp; if (d) setXp(S.xp + d, `Admin ${d>0?'+':''}${d} XP`); };
$('admLvlUp').onclick = () => { const next = levels()[App.level().lvl]; if (next) setXp(next.xp, `Admin เพิ่มเลเวลเป็น Lv.${next.lvl}`); };
$('admLvlDown').onclick = () => { const L = App.level(); if (L.lvl > 1) setXp(levels()[L.lvl-2].xp, `Admin ลดเลเวลเป็น Lv.${L.lvl-1}`); };
$('admXpBtn').onclick = () => { const v = $('admXpSet').value; if (v !== '') setXp(+v, 'Admin ตั้ง XP'); $('admXpSet').value = ''; };

$('btnAddLevel').onclick = () => {
  const last = S.levels[S.levels.length-1];
  S.levels.push({xp: (last ? last.xp : 0) + 100, name: 'เลเวลใหม่', pose: 'ตาเป็นดาว ⭐', poseId: 'star'});
  sortLevels(); adminLog(`เพิ่มเลเวล ${S.levels.length}`); save(); renderAll(); App.pushLevel(true);
};
$('levelBody').addEventListener('change', e => {
  const i = e.target.dataset.li; if (i === undefined) return;
  const f = e.target.dataset.f;
  if (f === 'poseId'){
    const lv = S.levels[i], wasDefault = !lv.pose || POSES.some(p => p.name === lv.pose);
    lv.poseId = e.target.value;
    if (wasDefault) lv.pose = POSES.find(p => p.id === lv.poseId).name;   // ชื่อท่ายังเป็นค่าเดิม → เปลี่ยนตาม
  } else S.levels[i][f] = f === 'xp' ? Math.max(0, parseInt(e.target.value) || 0) : e.target.value;
  sortLevels(); save(); e.target.blur(); renderAll(); App.pushLevel(true);
});
$('levelBody').addEventListener('click', e => {
  const i = e.target.dataset.ldel; if (i === undefined) return;
  if (!confirm(`ลบเลเวล ${+i+1} "${S.levels[i].name}"?`)) return;
  S.levels.splice(+i, 1); sortLevels(); adminLog(`ลบเลเวล ${+i+1}`); save(); renderAll(); App.pushLevel(true);
});

// กันการกดส่วนของ Admin ตอนล็อก (เผื่อหลุดจาก CSS) และนับเวลาใช้งานเพื่อล็อกอัตโนมัติ
document.addEventListener('click', e => {
  if (!Admin.isAdmin() && e.target.closest('.admin-only, .admin-edit')){ e.preventDefault(); e.stopImmediatePropagation(); }
  else Admin.touch();
}, true);
document.addEventListener('keydown', () => Admin.touch(), true);

function download(name, text, type){
  const a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([text],{type})); a.download = name; a.click();
  setTimeout(()=>URL.revokeObjectURL(a.href), 1000);
}

/* =====================================================================
   7) START
   ===================================================================== */
if ('Notification' in window && Notification.permission === 'default'){
  document.addEventListener('click', () => Notification.requestPermission(), {once:true});
}
Admin.restoreSession();
renderAll();
App._lastLvl = App.level().lvl;
Device.connect(S.conn.mode);
// โหมด Bluetooth: แตะป้ายสถานะมุมขวาบนเพื่อเชื่อม (เบราว์เซอร์ต้องให้ผู้ใช้กดเองครั้งแรก)
document.querySelector('header .conn').addEventListener('click', () => {
  if (Device.mode === 'ble' && !Device.connected) Device.connect('ble', true);
});
syncSleepState(true);
setInterval(() => syncSleepState(false), 30000);
requestAnimationFrame(eyeLoop);
