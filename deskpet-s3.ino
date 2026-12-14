#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h> // نصب کتابخانه: WebSockets by Markus Sattler
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>

// ================= تنظیمات کاربری و امنیتی =================
const char* DEFAULT_WIFI_SSID = "Mohamad";
const char* DEFAULT_WIFI_PASS = "123456789";
const char* AP_PORTAL_SSID    = "DeskPet-S3-Setup";

// اطلاعات ورود به صفحه Web OTA امن
const char* OTA_USER          = "admin";
const char* OTA_PASS          = "deskpet1234";

// مختصات جغرافیایی سبزوار برای سرویس Open-Meteo (بدون نیاز به API Key)
const float cityLat           = 36.2126f;
const float cityLon           = 57.6819f;

// تنظیمات ساعت ایران (+3:30 = 12600 ثانیه)
const char* ntpServer         = "pool.ntp.org";
const long  gmtOffset_sec     = 12600;
const int   daylightOffset    = 0;

// ================= تنظیمات سخت‌افزار =================
#define SCREEN_WIDTH          128
#define SCREEN_HEIGHT         64
#define OLED_RESET            -1
#define SCREEN_ADDRESS        0x3C

#define I2C_SDA               8
#define I2C_SCL               9
#define BUZZER_PIN            4
#define TOUCH_PIN             5   // تاچ داخلی ESP32-S3
#define VIBRO_PIN             6   // موتور ویبره (از طریق ترانزیستور و مقاومت 1k)

// تنظیمات پایش ولتاژ باتری (پس از اتصال تقسیم مقاومتی 2x100k به GPIO 1 این مقدار را true کن)
#define BATTERY_PIN           1     // GPIO 1 = ADC1_CH0 (سازگار با Wi-Fi)
#define BATTERY_ADC_ENABLED   false
#define BATTERY_DIVIDER_RATIO 2.0f  // نسبت دو مقاومت مساوی 100kΩ + 100kΩ

#define TOUCH_SENSITIVITY     3000
#define DIZZY_THRESHOLD       22.0f
#define WAKE_UP_HOUR          8
#define PET_STATS_MAGIC       0x50455432UL

// ================= تعریف ساختارها =================
enum PetMood : uint8_t {
  NORMAL,
  HAPPY,
  DIZZY,
  ANGRY,
  SLEEPING,
  FOCUSED,
  LOVE,
  CURIOUS,
  SURPRISED,
  BORED,
  COOL,
  WINK,
  SAD,
  GIGGLE,
  YAWN,
  SNEEZE,
  HICCUP,
  DOZING,
  FLY_CHASE,
  LOOK_UP,
  STUDY,
  GUARD,
  GUARD_ALERT,
  EXCITED,
  ALARM_RING,
  GRUDGE,
  EATING,
  COFFEE
};

enum SoundEffect : uint8_t {
  SOUND_BOOT,
  SOUND_HAPPY,
  SOUND_DIZZY,
  SOUND_ANGRY,
  SOUND_CHIRP,
  SOUND_NOTIF,
  SOUND_CALL,
  SOUND_POMO_DONE,
  SOUND_LOVE,
  SOUND_CURIOUS,
  SOUND_SURPRISED,
  SOUND_PURR,
  SOUND_GIGGLE,
  SOUND_SNEEZE,
  SOUND_YAWN,
  SOUND_HICCUP,
  SOUND_SAD,
  SOUND_GUARD_WARN,
  SOUND_ALARM,
  SOUND_CLOCK_ALARM,
  SOUND_EAT,
  SOUND_COFFEE
};

struct PetStats {
  uint32_t magic;
  float    energy;
  float    fullness;
  float    happiness;
  float    grudge;
  float    playfulness;
  float    affection;
  float    curiosity;
  uint32_t totalPets;
  uint32_t totalFeeds;
};

struct SharedData {
  char weather[24];
  char tempStr[12];
  char timeStr[8];
  char ipStr[18];
  char apIpStr[18];
  char wifiSsid[33];
  char wifiPass[65];
  char staticIpStr[18];
  char staticGwStr[18];
  int  tempVal;
  int  currentHour;
  int  currentMinute;
  bool timeSynced;
  bool wifiConnected;
  bool portalActive;

  // مدیریت باتری و حالت ذخیره انرژی
  bool  powerSaveMode;
  bool  batteryMonActive;
  int   batteryPercent;
  float batteryVoltage;

  // نوتیفیکیشن و بنر روی صفحه
  bool          notifActive;
  uint8_t       notifType;
  char          notifTitle[22];
  char          notifBody[44];
  unsigned long notifStartTime;
  unsigned long notifDuration;

  // تایمر تمرکز (Pomodoro)
  bool          pomoActive;
  unsigned long pomoStartTime;
  unsigned long pomoTotalMs;

  // حالت‌های ویژه
  bool          studyMode;
  bool          guardMode;
  PetMood       liveMood;

  // تغییر حس دستی از وب‌سرور
  bool          remoteMoodActive;
  bool          remoteMoodPermanent;
  PetMood       remoteMood;
  unsigned long remoteMoodStart;
  unsigned long remoteMoodDuration;

  unsigned long lastWebActivity;

  // تنظیمات زنگ ساعت
  bool          alarmEnabled;
  int           alarmHour;
  int           alarmMinute;
  bool          alarmRinging;
  unsigned long alarmRingStart;

  PetStats      stats;
};

struct EyeMorphState {
  float wL, wR;
  float hL, hR;
  float yL, yR;
  float radL, radR;
  float topLid;
  float angrySlant;
  float sadSlant;
};

// ================= فایل مانیفست و آیکون وب‌اپلیکیشن (PWA) =================
const char PWA_MANIFEST_JSON[] PROGMEM = R"rawliteral({
  "name": "DeskPet-S3 Companion",
  "short_name": "DeskPet",
  "start_url": "/",
  "display": "standalone",
  "orientation": "portrait",
  "background_color": "#0f1115",
  "theme_color": "#0f1115",
  "icons": [
    {
      "src": "/icon.svg",
      "sizes": "any",
      "type": "image/svg+xml",
      "purpose": "any maskable"
    }
  ]
})rawliteral";

const char PWA_ICON_SVG[] PROGMEM = R"rawliteral(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 192 192">
  <rect width="192" height="192" rx="44" fill="#0f1115"/>
  <rect x="20" y="20" width="152" height="152" rx="32" fill="#181c24" stroke="#38bdf8" stroke-width="6"/>
  <rect x="44" y="64" width="42" height="58" rx="14" fill="#38bdf8"/>
  <rect x="106" y="64" width="42" height="58" rx="14" fill="#38bdf8"/>
</svg>)rawliteral";

// ================= صفحه HTML وب‌اپلیکیشن زنده (PWA + WebSocket + کافئین) =================
const char WEB_DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="fa" dir="rtl"><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<meta name="theme-color" content="#0f1115">
<meta name="mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
<link rel="manifest" href="/manifest.json">
<link rel="icon" type="image/svg+xml" href="/icon.svg">
<link rel="apple-touch-icon" href="/icon.svg">
<title>DeskPet-S3 App</title>
<style>
  :root{--bg:#0f1115;--card:#181c24;--btn:#262d3d;--txt:#eef2f7;--muted:#94a3b8;--accent:#38bdf8}
  *{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
  body{font-family:tahoma,sans-serif;background:var(--bg);color:var(--txt);margin:0;padding:12px 12px 26px;text-align:center}
  .topbar{display:flex;justify-content:space-between;align-items:center;max-width:460px;margin:0 auto 10px;padding:4px 6px}
  .title{font-size:17px;font-weight:bold;color:#7dd3fc}
  .ws-pill{display:flex;align-items:center;gap:6px;background:#1e293b;padding:4px 10px;border-radius:99px;font-size:11px;color:#cbd5e1}
  .dot{width:8px;height:8px;border-radius:50%;background:#f59e0b}
  .dot.ok{background:#22c55e;box-shadow:0 0 8px #22c55e}
  .card{background:var(--card);border-radius:16px;padding:14px;margin:10px auto;max-width:460px;box-shadow:0 6px 20px rgba(0,0,0,.35);border:1px solid #222836}
  h2{margin:0 0 8px;font-size:15px;color:#7dd3fc;display:flex;justify-content:space-between;align-items:center}
  .stats{display:flex;justify-content:space-around;flex-wrap:wrap;gap:6px;font-size:12px;color:#cbd5e1;margin-top:6px}
  .badge{background:#1e293b;color:var(--accent);padding:3px 9px;border-radius:99px;font-size:11px}
  .grid{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-top:10px}
  .grid2{display:grid;grid-template-columns:repeat(2,1fr);gap:8px;margin-top:10px}
  button,.linkbtn{background:var(--btn);color:#f8fafc;border:none;border-radius:11px;padding:11px 6px;font-size:12px;cursor:pointer;transition:.12s;text-decoration:none;display:inline-block}
  button:active,.linkbtn:active{transform:scale(.95);background:#3b82f6}
  .btn-g{background:#14532d}.btn-r{background:#7f1d1d}.btn-b{background:#1e3a8a}.btn-o{background:#78350f}
  .row{display:flex;gap:8px;margin-top:10px}
  input{flex:1;background:var(--bg);border:1px solid #334155;border-radius:10px;color:#fff;padding:10px;font-size:12px}
  .bar-wrap{text-align:right;margin:7px 0;font-size:12px}
  .bar-hd{display:flex;justify-content:space-between;margin-bottom:3px;color:#cbd5e1}
  .bar-bg{background:var(--bg);border-radius:99px;height:8px;overflow:hidden}
  .bar-fl{height:100%;border-radius:99px;transition:width .35s}
  .ip-note{font-size:11px;color:var(--muted);margin-top:8px;direction:ltr}
</style></head><body>

<div class="topbar">
  <div class="title">DeskPet-S3</div>
  <div class="ws-pill"><span id="wsDot" class="dot"></span><span id="wsTxt">در حال اتصال...</span></div>
</div>

<div class="card">
  <div class="stats" style="margin-top:0">
    <span id="stTime">--:--</span>
    <span id="stTemp">--C</span>
    <span id="stBond">Bond: --</span>
    <span class="badge" id="stMood">حالت: --</span>
    <span class="badge" id="stPersona">شخصیت: --</span>
  </div>
</div>

<div class="card">
  <h2><span>باتری و انرژی</span><span class="badge" id="stBat">--</span></h2>
  <div class="bar-wrap" id="batBarWrap" style="display:none">
    <div class="bar-bg"><div id="bBat" class="bar-fl" style="width:0;background:#22c55e"></div></div>
  </div>
  <div class="grid2">
    <button id="btnEco" onclick="send('PWR:TOGGLE')">ذخیره باتری: خاموش</button>
    <button onclick="send('IP')">نمایش آی‌پی روی OLED</button>
  </div>
</div>

<div class="card">
  <h2><span>موتور نیازها و شخصیت</span></h2>
  <div class="bar-wrap"><div class="bar-hd"><span>انرژی</span><span id="vEn">--%</span></div><div class="bar-bg"><div id="bEn" class="bar-fl" style="width:0;background:#38bdf8"></div></div></div>
  <div class="bar-wrap"><div class="bar-hd"><span>سیری</span><span id="vFu">--%</span></div><div class="bar-bg"><div id="bFu" class="bar-fl" style="width:0;background:#4ade80"></div></div></div>
  <div class="bar-wrap"><div class="bar-hd"><span>شادی</span><span id="vHa">--%</span></div><div class="bar-bg"><div id="bHa" class="bar-fl" style="width:0;background:#facc15"></div></div></div>
  <div class="bar-wrap"><div class="bar-hd"><span>دلخوری</span><span id="vGr">--%</span></div><div class="bar-bg"><div id="bGr" class="bar-fl" style="width:0;background:#f87171"></div></div></div>
  <div class="stats" style="margin-top:8px">
    <span id="trPlay">بازیگوشی: --</span>
    <span id="trAff">مهربانی: --</span>
    <span id="trCur">کنجکاوی: --</span>
  </div>
  <div class="bar-wrap" style="margin-top:10px;padding-top:8px;border-top:1px solid #262d3d">
    <div class="bar-hd">
      <span>بیداری کافئین <small id="vCafCups" style="color:#f59e0b"></small></span>
      <span id="vCafTime">خاموش</span>
    </div>
    <div class="bar-bg"><div id="bCaf" class="bar-fl" style="width:0;background:#f59e0b"></div></div>
  </div>
  <div class="grid2">
    <button class="btn-g" onclick="send('FEED')">غذا دادن</button>
    <button class="btn-o" onclick="send('COFFEE')">قهوه دادن</button>
    <button class="btn-b" onclick="send('PLAY')">بازی کردن</button>
    <button class="btn-r" onclick="if(confirm('بازنشانی نیازها و شخصیت؟'))send('STATS:RESET')">ریست شخصیت</button>
  </div>
</div>

<div class="card">
  <h2><span>حالت‌های ویژه</span></h2>
  <div class="grid">
    <button class="btn-b" onclick="send('STUDY:1')">مطالعه روشن</button>
    <button onclick="send('STUDY:0')">مطالعه خاموش</button>
    <button class="btn-r" onclick="send('GUARD:1')">نگهبان روشن</button>
    <button class="btn-g" onclick="send('GUARD:0')">نگهبان خاموش</button>
    <button class="btn-b" onclick="send('POMO:25')">پومودورو ۲۵د</button>
    <button onclick="send('POMO:0')">توقف تایمر</button>
  </div>
</div>

<div class="card">
  <h2><span>احساسات و انیمیشن‌ها</span></h2>
  <div class="grid">
    <button onclick="send('MOOD:NORMAL')">عادی</button>
    <button onclick="send('MOOD:HAPPY')">خوشحال</button>
    <button onclick="send('MOOD:LOVE')">عاشق</button>
    <button onclick="send('MOOD:COOL')">عینکی</button>
    <button onclick="send('MOOD:CURIOUS')">کنجکاو</button>
    <button onclick="send('MOOD:EXCITED')">ذوق‌زده</button>
    <button onclick="send('MOOD:ANGRY')">عصبانی</button>
    <button onclick="send('MOOD:GRUDGE')">قهر</button>
    <button onclick="send('MOOD:SAD')">غمگین</button>
    <button onclick="send('MOOD:SLEEP')">خواب</button>
    <button onclick="send('MOOD:SNEEZE')">عطسه</button>
    <button onclick="send('MOOD:FLY')">تعقیب مگس</button>
  </div>
</div>

<div class="card">
  <h2><span>زنگ ساعت (Alarm)</span><span class="badge" id="stAlarm">خاموش</span></h2>
  <div class="row">
    <input id="almTime" type="time" value="07:30">
    <button class="btn-g" onclick="setAlarm()">تنظیم زنگ</button>
  </div>
  <div class="grid" style="margin-top:8px">
    <button class="btn-r" onclick="send('ALARM:OFF')">حذف زنگ</button>
    <button class="btn-b" onclick="send('ALARM:TEST')">تست انیمیشن</button>
    <button onclick="send('ALARM:STOP')">قطع زنگ</button>
  </div>
</div>

<div class="card">
  <h2><span>ارسال پیام روی OLED</span></h2>
  <div class="row">
    <input id="msgIn" type="text" maxlength="36" placeholder="پیام انگلیسی کوتاه...">
    <button class="btn-b" onclick="sendMsg()">ارسال</button>
  </div>
</div>

<div class="card">
  <h2><span>سیستم، هات‌اسپات و آپدیت</span></h2>
  <div class="grid2">
    <a class="linkbtn btn-b" href="/wifi">تنظیمات Wi-Fi / آی‌پی</a>
    <a class="linkbtn btn-o" href="/ota">آپدیت امن Web OTA</a>
  </div>
  <div class="ip-note" id="stIp">http://deskpet.local</div>
</div>

<script>
  var ws=null, wsTimer=null;

  function setBar(idV,idB,val){
    var v=Math.round(val);
    if(idV) document.getElementById(idV).innerText=v+'%';
    document.getElementById(idB).style.width=v+'%';
  }

  function applyState(d){
    document.getElementById('stTime').innerText=d.time;
    document.getElementById('stTemp').innerText=(d.temp||'--')+' ('+d.weather+')';
    document.getElementById('stBond').innerText='Bond: '+d.bond+'%';
    document.getElementById('stMood').innerText='حالت: '+d.mood;
    document.getElementById('stPersona').innerText='شخصیت: '+d.persona;
    document.getElementById('stAlarm').innerText=(d.alarm==='OFF'?'خاموش':d.alarm);
    document.getElementById('stIp').innerText='IP: '+d.ip+'  |  http://deskpet.local';

    var ecoBtn=document.getElementById('btnEco');
    ecoBtn.innerText='ذخیره باتری: '+(d.eco?'روشن':'خاموش');
    ecoBtn.className=d.eco?'btn-g':'';

    var batBox=document.getElementById('batBarWrap');
    var batTxt=document.getElementById('stBat');
    if(d.batEn){
      batBox.style.display='block';
      batTxt.innerText=d.bat+'% ('+d.batV.toFixed(2)+'V)';
      var bEl=document.getElementById('bBat');
      bEl.style.width=d.bat+'%';
      bEl.style.background=(d.bat<=20)?'#ef4444':(d.bat<=45?'#f59e0b':'#22c55e');
    }else{
      batBox.style.display='none';
      batTxt.innerText='سنسور ولتاژ غیرفعال';
    }

    setBar('vEn','bEn',d.energy);
    setBar('vFu','bFu',d.fullness);
    setBar('vHa','bHa',d.happiness);
    setBar('vGr','bGr',d.grudge);
    document.getElementById('trPlay').innerText='بازیگوشی: '+Math.round(d.play);
    document.getElementById('trAff').innerText='مهربانی: '+Math.round(d.aff);
    document.getElementById('trCur').innerText='کنجکاوی: '+Math.round(d.cur);

    if(d.cafRem > 0){
      var cm = Math.floor(d.cafRem / 60);
      var cs = d.cafRem % 60;
      document.getElementById('vCafTime').innerText =
        String(cm).padStart(2,'0') + ':' + String(cs).padStart(2,'0');
      document.getElementById('vCafCups').innerText =
        (d.cafCups >= 2) ? ('(' + d.cafCups + ' فنجان - هایپر!)') : '(۱ فنجان)';
      var cp = d.cafTot > 0 ? Math.min(100, (d.cafRem / d.cafTot) * 100) : 0;
      var cEl = document.getElementById('bCaf');
      cEl.style.width = cp + '%';
      cEl.style.background = (d.cafCups >= 2) ? '#f97316' : '#f59e0b';
    }else{
      document.getElementById('vCafTime').innerText = 'خاموش';
      document.getElementById('vCafCups').innerText = '';
      document.getElementById('bCaf').style.width = '0%';
    }
  }

  function connectWS(){
    if(ws && (ws.readyState===0 || ws.readyState===1)) return;
    try{
      ws=new WebSocket('ws://'+location.hostname+':81/');
      ws.onopen=function(){
        document.getElementById('wsDot').className='dot ok';
        document.getElementById('wsTxt').innerText='ارتباط زنده (WS)';
      };
      ws.onmessage=function(ev){
        try{applyState(JSON.parse(ev.data));}catch(e){}
      };
      ws.onclose=function(){
        document.getElementById('wsDot').className='dot';
        document.getElementById('wsTxt').innerText='اتصال مجدد...';
        clearTimeout(wsTimer);
        wsTimer=setTimeout(connectWS,2000);
      };
      ws.onerror=function(){try{ws.close();}catch(e){}};
    }catch(e){}
  }

  function send(c){
    if(ws && ws.readyState===1){
      ws.send(c);
    }else{
      fetch('/cmd?c='+encodeURIComponent(c)).then(()=>setTimeout(loadFallback,250));
    }
  }
  function setAlarm(){var v=document.getElementById('almTime').value;if(v){send('ALARM:'+v);}}
  function sendMsg(){var v=document.getElementById('msgIn').value.trim();if(v){send('MSG:Web|'+v);document.getElementById('msgIn').value='';}}
  function loadFallback(){fetch('/status').then(r=>r.json()).then(applyState).catch(()=>{});}

  document.addEventListener('visibilitychange',function(){if(!document.hidden){connectWS();loadFallback();}});
  loadFallback();
  connectWS();
  setInterval(function(){if(!ws || ws.readyState!==1) loadFallback();},4000);
</script></body></html>
)rawliteral";

// ================= صفحه HTML پورتال Wi-Fi + آی‌پی ثابت اختیاری برای هات‌اسپات =================
const char WIFI_PORTAL_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="fa" dir="rtl"><head>
<meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>تنظیمات Wi-Fi و هات‌اسپات</title>
<style>
  body{font-family:tahoma,sans-serif;background:#0f1115;color:#eef2f7;margin:0;padding:14px;text-align:center}
  .card{background:#181c24;border-radius:14px;padding:16px;margin:10px auto;max-width:440px;box-shadow:0 4px 16px rgba(0,0,0,.35)}
  h2{margin:0 0 10px;font-size:16px;color:#7dd3fc}
  .hint{font-size:11px;color:#94a3b8;line-height:1.7;margin:6px 0}
  .net{display:flex;justify-content:space-between;align-items:center;background:#0f1115;padding:10px 12px;border-radius:10px;margin:6px 0;cursor:pointer;border:1px solid #262d3d;font-size:13px}
  .net:hover{border-color:#38bdf8}
  input{width:100%;box-sizing:border-box;background:#0f1115;border:1px solid #334155;border-radius:10px;color:#fff;padding:10px;margin:5px 0;font-size:13px;direction:ltr}
  button,.linkbtn{background:#262d3d;color:#fff;border:none;border-radius:10px;padding:11px;font-size:13px;cursor:pointer;width:100%;margin-top:8px;text-decoration:none;display:block;box-sizing:border-box}
  .btn-g{background:#14532d}.btn-b{background:#1e3a8a}.btn-r{background:#7f1d1d}
  #msg{margin-top:10px;font-size:13px;color:#4ade80}
</style></head><body>
<div class="card">
  <h2>اتصال Wi-Fi / هات‌اسپات گوشی</h2>
  <button class="btn-b" onclick="scanNets()">اسکن شبکه‌های اطراف</button>
  <div id="list" style="margin-top:10px;font-size:12px;color:#94a3b8">در حال جست‌وجو...</div>
</div>
<div class="card">
  <h2>اطلاعات شبکه و آی‌پی ثابت (اختیاری)</h2>
  <input id="ssid" type="text" placeholder="نام وای‌فای یا هات‌اسپات (SSID)">
  <input id="pass" type="password" placeholder="رمز عبور (Password)">
  <div class="hint">برای آی‌پی خودکار (DHCP) دو کادر زیر را خالی بگذار. اگر هات‌اسپات گوشی‌ات رنج ثابت دارد (مثل 192.168.43.x)، می‌توانی آی‌پی دلخواه بدهی؛ در صورت تغییر رنج، ربات خودکار به DHCP برمی‌گردد:</div>
  <input id="sip" type="text" placeholder="آی‌پی ثابت اختیاری (مثال: 192.168.43.200)">
  <input id="sgw" type="text" placeholder="گیت‌وی اختیاری (مثال: 192.168.43.1)">
  <button class="btn-g" onclick="saveWifi()">ذخیره و اتصال</button>
  <button class="btn-r" onclick="resetWifi()">پاک کردن تنظیمات وای‌فای</button>
  <a class="linkbtn" href="/">بازگشت به وب‌اپلیکیشن</a>
  <div id="msg"></div>
</div>
<script>
  function scanNets(){
    var l=document.getElementById('list');
    l.innerText='در حال اسکن شبکه‌ها...';
    fetch('/scan').then(r=>r.json()).then(arr=>{
      if(!arr.length){l.innerText='شبکه‌ای پیدا نشد.';return;}
      l.innerHTML='';
      arr.forEach(n=>{
        var d=document.createElement('div');
        d.className='net';
        d.innerHTML='<span>'+(n.enc?'🔒 ':'🔓 ')+n.ssid+'</span><span>'+n.rssi+' dBm</span>';
        d.onclick=()=>{document.getElementById('ssid').value=n.ssid;document.getElementById('pass').focus();};
        l.appendChild(d);
      });
    }).catch(()=>{l.innerText='خطا در اسکن شبکه‌ها';});
  }
  function saveWifi(){
    var s=document.getElementById('ssid').value.trim();
    var p=document.getElementById('pass').value;
    var sip=document.getElementById('sip').value.trim();
    var sgw=document.getElementById('sgw').value.trim();
    if(!s){alert('نام شبکه را وارد کنید');return;}
    var body='ssid='+encodeURIComponent(s)+'&pass='+encodeURIComponent(p)+
             '&sip='+encodeURIComponent(sip)+'&sgw='+encodeURIComponent(sgw);
    fetch('/wifi/save',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:body})
      .then(r=>r.text()).then(()=>{
        document.getElementById('msg').innerText='ذخیره شد! ربات در حال اتصال به '+s+' است... آدرس http://deskpet.local یا آی‌پی جدید روی OLED نمایش داده می‌شود.';
      }).catch(()=>{document.getElementById('msg').innerText='خطا در ارسال اطلاعات';});
  }
  function resetWifi(){
    if(!confirm('تنظیمات وای‌فای پاک شود؟'))return;
    fetch('/wifi/reset',{method:'POST'}).then(()=>{
      document.getElementById('msg').innerText='پاک شد و حالت Captive Portal فعال است.';
    });
  }
  scanNets();
</script></body></html>
)rawliteral";

// ================= صفحه HTML آپدیت امن Web OTA =================
const char OTA_PAGE_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="fa" dir="rtl"><head>
<meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Web OTA امن - DeskPet-S3</title>
<style>
  body{font-family:tahoma,sans-serif;background:#0f1115;color:#eef2f7;margin:0;padding:14px;text-align:center}
  .card{background:#181c24;border-radius:14px;padding:18px;margin:16px auto;max-width:440px;box-shadow:0 4px 16px rgba(0,0,0,.35)}
  h2{margin:0 0 10px;font-size:17px;color:#fbbf24}
  p{font-size:12px;color:#cbd5e1;line-height:1.7}
  input[type=file]{width:100%;background:#0f1115;border:1px dashed #475569;border-radius:10px;padding:14px;color:#fff;box-sizing:border-box;margin:10px 0}
  button,.linkbtn{background:#d97706;color:#fff;border:none;border-radius:10px;padding:12px;font-size:13px;cursor:pointer;width:100%;margin-top:8px;text-decoration:none;display:block;box-sizing:border-box}
  .linkbtn{background:#262d3d}
  .bar-bg{background:#0f1115;border-radius:99px;height:14px;overflow:hidden;margin-top:14px;display:none}
  .bar-fl{height:100%;width:0;background:#22c55e;transition:width .2s}
  #st{margin-top:12px;font-size:13px;color:#38bdf8}
</style></head><body>
<div class="card">
  <h2>آپدیت امن فریم‌ور (Web OTA)</h2>
  <p>فایل خروجی کامپایل‌شده با پسوند <b>.bin</b> را انتخاب کنید. در حین آپدیت، برق ربات را قطع نکنید.</p>
  <input id="binFile" type="file" accept=".bin">
  <button id="upBtn" onclick="startOta()">شروع آپدیت امن</button>
  <div class="bar-bg" id="barBox"><div class="bar-fl" id="bar"></div></div>
  <div id="st"></div>
  <a class="linkbtn" href="/">بازگشت به وب‌اپلیکیشن</a>
</div>
<script>
  function startOta(){
    var f=document.getElementById('binFile').files[0];
    if(!f){alert('ابتدا فایل .bin را انتخاب کنید');return;}
    if(!f.name.toLowerCase().endsWith('.bin')){alert('فقط فایل با پسوند .bin مجاز است');return;}
    var btn=document.getElementById('upBtn');
    var barBox=document.getElementById('barBox');
    var bar=document.getElementById('bar');
    var st=document.getElementById('st');
    btn.disabled=true;
    barBox.style.display='block';
    st.style.color='#38bdf8';
    st.innerText='در حال آپلود و رایت روی فلش...';
    var fd=new FormData();
    fd.append('firmware',f,f.name);
    var xhr=new XMLHttpRequest();
    xhr.open('POST','/update?size='+f.size,true);
    xhr.upload.onprogress=function(e){
      if(e.lengthComputable){
        var p=Math.round((e.loaded/e.total)*100);
        bar.style.width=p+'%';
        st.innerText='پیشرفت آپدیت: '+p+'%';
      }
    };
    xhr.onload=function(){
      if(xhr.status===200){
        bar.style.width='100%';
        st.style.color='#4ade80';
        st.innerText='آپدیت با موفقیت انجام شد! ربات در حال راه‌اندازی مجدد است...';
        setTimeout(()=>{location.href='/';},6000);
      }else{
        st.style.color='#f87171';
        st.innerText='خطا در آپدیت: '+xhr.responseText;
        btn.disabled=false;
      }
    };
    xhr.onerror=function(){
      st.style.color='#f87171';
      st.innerText='اتصال قطع شد!';
      btn.disabled=false;
    };
    xhr.send(fd);
  }
</script></body></html>
)rawliteral";

// ================= اشیا و متغیرهای سراسری =================
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
Adafruit_MPU6050 mpu;
Preferences prefs;
WebServer webServer(80);
WebSocketsServer webSocket(81);
DNSServer dnsServer;
bool mpuAvailable = false;

PetMood currentMood   = NORMAL;
PetMood displayedMood = NORMAL;

QueueHandle_t soundQueue = nullptr;
SemaphoreHandle_t dataMutex = nullptr;

PetStats petStats = {
  PET_STATS_MAGIC,
  85.0f, 80.0f, 75.0f, 0.0f,
  50.0f, 50.0f, 50.0f,
  0, 0
};

SharedData sharedData = {
  "Clear", "", "--:--", "", "192.168.4.1", "", "", "", "", 22, 12, 0, false, false, false,
  false, BATTERY_ADC_ENABLED, 100, 4.10f,
  false, 1, "", "", 0, 5000,
  false, 0, 0,
  false, false, NORMAL,
  false, false, NORMAL, 0, 8000,
  0,
  false, 7, 30, false, 0,
  petStats
};

EyeMorphState eyeMorph = {
  32.0f, 32.0f, 34.0f, 34.0f, 18.0f, 18.0f, 7.0f, 7.0f, 0.0f, 0.0f, 0.0f
};

uint8_t       transPhase     = 0;
float         transProgress  = 0.0f;
PetMood       pendingMood    = NORMAL;

// فلگ‌های همگام‌سازی و ذخیره امن روی هسته ۱
volatile int           bondLevel              = 50;
volatile bool          bondDirty              = false;
unsigned long          lastBondSaveTime       = 0;
volatile bool          statsDirty             = false;
volatile bool          statsSaveImmediate     = false;
unsigned long          lastStatsSaveTime      = 0;
unsigned long          lastNeedsTickTime      = 0;
volatile bool          alarmPrefsDirty        = false;
volatile int           lastAlarmTriggerKey    = -1;
volatile unsigned long lastAlarmSoundMs       = 0;

// فلگ‌های باتری و ذخیره انرژی
volatile bool          powerSaveDirty         = false;
volatile bool          powerSaveApplyNet      = false;
unsigned long          lastBatterySampleMs    = 0;
bool                   lowBatteryNotified     = false;
uint8_t                appliedOledContrast    = 220;

// فلگ‌های شبکه، WebSocket و Captive Portal
volatile bool          wifiPrefsDirty         = false;
volatile bool          wifiReconnectRequested = false;
volatile bool          forcePortalRequested   = false;
volatile bool          wifiScanBusy           = false;
volatile bool          wsPushImmediate        = false;

// فلگ‌های Web OTA امن
volatile bool          otaInProgress          = false;
volatile int           otaProgressPct         = 0;
bool                   otaAuthOk              = false;
bool                   otaValidBinary         = false;
bool                   otaFirstChunk          = true;
size_t                 otaExpectedSize        = 0;
size_t                 otaWritten             = 0;
char                   otaErrorMsg[64]        = "";

// فلگ‌های غذا، بازی، ریست و کافئین
volatile bool          pendingFeedAction      = false;
volatile bool          pendingPlayAction      = false;
volatile bool          pendingStatsReset      = false;
volatile bool          pendingCoffeeAction    = false;
volatile unsigned long caffeineUntilMs        = 0;
volatile unsigned long caffeineTotalMs        = 0;
volatile uint8_t       caffeineCups           = 0;
bool                   caffeineWasActive      = false;
unsigned long          lastHyperBuzzMs        = 0;

uint8_t  hourlyVisits[24]   = {0};
int      lastRecordedHour   = -1;

volatile unsigned long vibroPulseEnd   = 0;
volatile uint8_t       vibroPulsePower = 0;

unsigned long moodTimer           = 0;
unsigned long lastInteractionTime = 0;
unsigned long lastTouchTime       = 0;
unsigned long lastMicroBehavior   = 0;
unsigned long nextMicroInterval   = 45000;

unsigned long lastBlinkTime       = 0;
unsigned long blinkStepTime       = 0;
unsigned long nextBlinkInterval   = 3000;
uint8_t       blinkPhase          = 0;
bool          pendingDoubleBlink  = false;
unsigned long lastAutoWinkTime    = 0;
bool          curiousTiltRight    = true;

float         shakeEnergy      = 0.0f;
float         prevTotalAccel   = 9.81f;
uint8_t       upsideDownCount  = 0;
uint8_t       surpriseCount    = 0;
unsigned long lastSurpriseTime = 0;
bool          angryAfterDizzy  = false;

uint8_t       knockCount       = 0;
unsigned long lastKnockTime    = 0;
unsigned long knockStirUntil   = 0;

volatile unsigned long guardArmedAt     = 0;
volatile unsigned long guardWarnUntil   = 0;
volatile unsigned long guardAlarmUntil  = 0;
unsigned long lastGuardWarnSnd = 0;
unsigned long lastGuardAlertTx = 0;

bool          sneezeSoundPlayed   = false;
unsigned long lastHiccupJump      = 0;
unsigned long lastSadWhimper      = 0;
unsigned long lastPurrTime        = 0;
unsigned long lastGiggleSoundTime = 0;

unsigned long lastChirpTime       = 0;
unsigned long nextChirpInterval   = 22000;

float eyeX = 0.0f, eyeY = 0.0f;
float saccadeX = 0.0f, saccadeY = 0.0f;
unsigned long lastSaccadeTime     = 0;
unsigned long nextSaccadeInterval = 2200;

float         touchBaseline       = 30000.0f;
float         touchFiltered       = 30000.0f;
bool          touchRawActive      = false;
bool          rawTouchState       = false;
bool          touchState          = false;
unsigned long lastTouchBounce     = 0;
unsigned long touchPressStart     = 0;
unsigned long lastTapReleaseTime  = 0;
uint8_t       tapCount            = 0;
uint8_t       holdStage           = 0;

// ================= توابع کمکی =================
bool isParametricMood(PetMood m) {
  return (m == NORMAL || m == SLEEPING || m == BORED || m == FOCUSED ||
          m == ANGRY  || m == SAD      || m == CURIOUS || m == LOOK_UP ||
          m == EXCITED || m == DOZING  || m == HICCUP || m == GRUDGE);
}

const char* getMoodLabel(PetMood m) {
  switch (m) {
    case NORMAL:      return "عادی";
    case HAPPY:       return "خوشحال";
    case DIZZY:       return "سرگیجه";
    case ANGRY:       return "عصبانی";
    case SLEEPING:    return "خواب";
    case FOCUSED:     return "تمرکز";
    case LOVE:        return "عاشق";
    case CURIOUS:     return "کنجکاو";
    case SURPRISED:   return "متعجب";
    case BORED:       return "بی‌حوصله";
    case COOL:        return "عینکی";
    case WINK:        return "چشمک";
    case SAD:         return "غمگین";
    case GIGGLE:      return "قلقلک";
    case YAWN:        return "خمیازه";
    case SNEEZE:      return "عطسه";
    case HICCUP:      return "سکسکه";
    case DOZING:      return "چرت";
    case FLY_CHASE:   return "بازی";
    case LOOK_UP:     return "نگاه";
    case STUDY:       return "مطالعه";
    case GUARD:       return "نگهبان";
    case GUARD_ALERT: return "آژیر!";
    case EXCITED:     return "ذوق‌زده";
    case ALARM_RING:  return "زنگ ساعت";
    case GRUDGE:      return "قهر";
    case EATING:      return "غذاخوردن";
    case COFFEE:      return "کافئین";
    default:          return "عادی";
  }
}

void setOledContrast(uint8_t contrast) {
  if (contrast == appliedOledContrast) return;
  appliedOledContrast = contrast;
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(contrast);
}

// تبدیل واقعی ولتاژ باتری لیتیوم ۳.۷ ولتی به درصد (منحنی غیرخطی Li-Po)
int lipoVoltageToPercent(float v) {
  if (v >= 4.20f) return 100;
  if (v >= 4.00f) return 80 + (int)((v - 4.00f) / 0.20f * 20.0f);
  if (v >= 3.85f) return 55 + (int)((v - 3.85f) / 0.15f * 25.0f);
  if (v >= 3.70f) return 25 + (int)((v - 3.70f) / 0.15f * 30.0f);
  if (v >= 3.50f) return 8  + (int)((v - 3.50f) / 0.20f * 17.0f);
  if (v >= 3.30f) return (int)((v - 3.30f) / 0.20f * 8.0f);
  return 0;
}

void triggerNotification(uint8_t type, const char* title, const char* body, unsigned long durationMs);
void playSound(uint8_t effect);

void updateBatteryReading() {
#if BATTERY_ADC_ENABLED
  uint32_t mvSum = 0;
  for (int i = 0; i < 8; i++) {
    mvSum += analogReadMilliVolts(BATTERY_PIN);
  }
  float rawV = ((float)mvSum / 8000.0f) * BATTERY_DIVIDER_RATIO;
  static float filtV = 0.0f;
  if (filtV < 1.0f) filtV = rawV;
  else filtV = filtV * 0.85f + rawV * 0.15f;

  int pct = lipoVoltageToPercent(filtV);
  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    sharedData.batteryMonActive = true;
    sharedData.batteryVoltage   = filtV;
    sharedData.batteryPercent   = pct;
    xSemaphoreGive(dataMutex);
  }

  if (pct <= 15 && !lowBatteryNotified) {
    lowBatteryNotified = true;
    char msg[24];
    snprintf(msg, sizeof(msg), "Battery %d%% (%.2fV)", pct, filtV);
    triggerNotification(4, "Low Battery!", msg, 6000);
    playSound(SOUND_SAD);
  } else if (pct >= 25) {
    lowBatteryNotified = false;
  }
#endif
}

void playSound(uint8_t effect) {
  if (soundQueue != nullptr && !otaInProgress) {
    xQueueSend(soundQueue, &effect, 0);
  }
}

void triggerVibro(uint8_t power, unsigned long durationMs) {
  if (otaInProgress) return;
  vibroPulsePower = power;
  vibroPulseEnd   = millis() + durationMs;
}

void sendBleMessage(const char* msg) {}

void clampPetStats(PetStats& s) {
  s.energy      = constrain(s.energy,      0.0f, 100.0f);
  s.fullness    = constrain(s.fullness,    0.0f, 100.0f);
  s.happiness   = constrain(s.happiness,   0.0f, 100.0f);
  s.grudge      = constrain(s.grudge,      0.0f, 100.0f);
  s.playfulness = constrain(s.playfulness, 0.0f, 100.0f);
  s.affection   = constrain(s.affection,   0.0f, 100.0f);
  s.curiosity   = constrain(s.curiosity,   0.0f, 100.0f);
}

void resetPetStatsDefaults() {
  petStats.magic       = PET_STATS_MAGIC;
  petStats.energy      = 85.0f;
  petStats.fullness    = 80.0f;
  petStats.happiness   = 75.0f;
  petStats.grudge      = 0.0f;
  petStats.playfulness = 50.0f;
  petStats.affection   = 50.0f;
  petStats.curiosity   = 50.0f;
  petStats.totalPets   = 0;
  petStats.totalFeeds  = 0;
  statsDirty           = true;
  statsSaveImmediate   = true;
}

void adjustStats(float dEnergy, float dFull, float dHappy, float dGrudge,
                 float dPlay = 0.0f, float dAff = 0.0f, float dCur = 0.0f) {
  petStats.energy      += dEnergy;
  petStats.fullness    += dFull;
  petStats.happiness   += dHappy;
  petStats.grudge      += dGrudge;
  petStats.playfulness += dPlay;
  petStats.affection   += dAff;
  petStats.curiosity   += dCur;
  clampPetStats(petStats);
  statsDirty = true;
}

const char* getPersonalityLabel(const PetStats& s) {
  if (s.grudge >= 60.0f) return "دلخور";
  if (s.fullness < 22.0f) return "گرسنه";
  if (s.energy < 25.0f) return "خواب‌آلود";
  if (s.affection >= s.playfulness && s.affection >= s.curiosity) return "مهربان";
  if (s.playfulness >= s.curiosity) return "بازیگوش";
  return "کنجکاو";
}

void changeBond(int delta) {
  int next = constrain(bondLevel + delta, 0, 100);
  if (next != bondLevel) {
    bondLevel = next;
    bondDirty = true;
  }
}

void recordDailyHabit(int hour) {
  if (hour >= 0 && hour < 24 && hour != lastRecordedHour) {
    lastRecordedHour = hour;
    if (hourlyVisits[hour] < 30) {
      hourlyVisits[hour]++;
      prefs.putBytes("habits", hourlyVisits, sizeof(hourlyVisits));
    }
  }
}

void calibrateTouch() {
  uint64_t sum = 0;
  for (int i = 0; i < 20; i++) {
    sum += touchRead(TOUCH_PIN);
    delay(15);
  }
  touchBaseline = (float)(sum / 20);
  touchFiltered = touchBaseline;
}

bool readInternalTouch() {
  uint32_t raw = touchRead(TOUCH_PIN);
  touchFiltered = touchFiltered * 0.65f + (float)raw * 0.35f;

  float pressThreshold   = touchBaseline + (float)TOUCH_SENSITIVITY;
  float releaseThreshold = touchBaseline + ((float)TOUCH_SENSITIVITY * 0.55f);

  if (!touchRawActive && touchFiltered > pressThreshold) {
    touchRawActive = true;
  } else if (touchRawActive && touchFiltered < releaseThreshold) {
    touchRawActive = false;
  }

  if (!touchRawActive && fabsf(touchFiltered - touchBaseline) < ((float)TOUCH_SENSITIVITY * 0.5f)) {
    touchBaseline = touchBaseline * 0.995f + touchFiltered * 0.005f;
  }

  return touchRawActive;
}

void triggerNotification(uint8_t type, const char* title, const char* body, unsigned long durationMs) {
  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    sharedData.notifActive     = true;
    sharedData.notifType       = type;
    sharedData.notifStartTime  = millis();
    sharedData.notifDuration   = durationMs;
    sharedData.lastWebActivity = millis();

    strncpy(sharedData.notifTitle, title, sizeof(sharedData.notifTitle) - 1);
    sharedData.notifTitle[sizeof(sharedData.notifTitle) - 1] = '\0';

    strncpy(sharedData.notifBody, body, sizeof(sharedData.notifBody) - 1);
    sharedData.notifBody[sizeof(sharedData.notifBody) - 1] = '\0';
    xSemaphoreGive(dataMutex);
  }
}

void buildStatusJson(char* outBuf, size_t outSize) {
  char tStr[8] = "--:--";
  char tmpStr[12] = "";
  char wStr[24] = "Clear";
  char almStr[10] = "OFF";
  char ipStr[18] = "Offline";
  bool sMode = false, gMode = false, eco = false, batEn = false;
  int  batPct = 100;
  float batV  = 4.10f;
  PetMood m   = NORMAL;
  PetStats snap = petStats;

  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    strncpy(tStr, sharedData.timeStr, sizeof(tStr) - 1);
    strncpy(tmpStr, sharedData.tempStr, sizeof(tmpStr) - 1);
    strncpy(wStr, sharedData.weather, sizeof(wStr) - 1);
    if (sharedData.wifiConnected) strncpy(ipStr, sharedData.ipStr, sizeof(ipStr) - 1);
    else if (sharedData.portalActive) strncpy(ipStr, sharedData.apIpStr, sizeof(ipStr) - 1);
    sMode  = sharedData.studyMode;
    gMode  = sharedData.guardMode;
    eco    = sharedData.powerSaveMode;
    batEn  = sharedData.batteryMonActive;
    batPct = sharedData.batteryPercent;
    batV   = sharedData.batteryVoltage;
    m      = sharedData.liveMood;
    snap   = sharedData.stats;
    if (sharedData.alarmEnabled) {
      snprintf(almStr, sizeof(almStr), "%02d:%02d", sharedData.alarmHour, sharedData.alarmMinute);
    }
    xSemaphoreGive(dataMutex);
  }

  unsigned long nowMs   = millis();
  unsigned long cafEnd  = caffeineUntilMs;
  unsigned long cafRem  = (cafEnd > 0 && (long)(cafEnd - nowMs) > 0) ? ((cafEnd - nowMs) / 1000UL) : 0;
  unsigned long cafTot  = caffeineTotalMs / 1000UL;
  uint8_t       cafCups = (cafRem > 0) ? caffeineCups : 0;

  snprintf(outBuf, outSize,
           "{\"time\":\"%s\",\"temp\":\"%s\",\"weather\":\"%s\",\"bond\":%d,"
           "\"study\":%s,\"guard\":%s,\"alarm\":\"%s\",\"eco\":%s,"
           "\"batEn\":%s,\"bat\":%d,\"batV\":%.2f,\"mood\":\"%s\",\"ip\":\"%s\","
           "\"energy\":%.1f,\"fullness\":%.1f,\"happiness\":%.1f,\"grudge\":%.1f,"
           "\"play\":%.1f,\"aff\":%.1f,\"cur\":%.1f,\"persona\":\"%s\","
           "\"cafRem\":%lu,\"cafTot\":%lu,\"cafCups\":%u}",
           tStr, tmpStr, wStr, (int)bondLevel,
           sMode ? "true" : "false", gMode ? "true" : "false", almStr,
           eco ? "true" : "false",
           batEn ? "true" : "false", batPct, batV, getMoodLabel(m), ipStr,
           snap.energy, snap.fullness, snap.happiness, snap.grudge,
           snap.playfulness, snap.affection, snap.curiosity, getPersonalityLabel(snap),
           cafRem, cafTot, (unsigned int)cafCups);
}

void handleBleCommand(const char* raw) {
  char buf[96];
  strncpy(buf, raw, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = '\0';

  size_t len = strlen(buf);
  while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
    buf[--len] = '\0';
  }
  if (len == 0) return;

  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    sharedData.lastWebActivity = millis();
    xSemaphoreGive(dataMutex);
  }

  if (strcasecmp(buf, "FEED") == 0) {
    pendingFeedAction = true;
  }
  else if (strcasecmp(buf, "PLAY") == 0) {
    pendingPlayAction = true;
  }
  else if (strcasecmp(buf, "COFFEE") == 0) {
    pendingCoffeeAction = true;
  }
  else if (strcasecmp(buf, "STATS:RESET") == 0) {
    pendingStatsReset = true;
  }
  else if (strncmp(buf, "PWR:", 4) == 0) {
    char* arg = buf + 4;
    bool newEco = false;
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (strcasecmp(arg, "TOGGLE") == 0) sharedData.powerSaveMode = !sharedData.powerSaveMode;
      else sharedData.powerSaveMode = (atoi(arg) > 0);
      newEco = sharedData.powerSaveMode;
      xSemaphoreGive(dataMutex);
    }
    powerSaveDirty    = true;
    powerSaveApplyNet = true;
    triggerNotification(1, "Battery Eco", newEco ? "Eco Mode ON" : "Eco Mode OFF", 2500);
    playSound(SOUND_CHIRP);
  }
  else if (strcasecmp(buf, "WIFI:PORTAL") == 0) {
    forcePortalRequested = true;
    triggerNotification(1, "WiFi Setup", AP_PORTAL_SSID, 4000);
  }
  else if (strcasecmp(buf, "IP") == 0) {
    char ipInfo[24] = "Offline";
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (sharedData.wifiConnected) strncpy(ipInfo, sharedData.ipStr, sizeof(ipInfo) - 1);
      else if (sharedData.portalActive) strncpy(ipInfo, sharedData.apIpStr, sizeof(ipInfo) - 1);
      xSemaphoreGive(dataMutex);
    }
    triggerNotification(1, "deskpet.local", ipInfo, 5000);
  }
  else if (strncmp(buf, "MSG:", 4) == 0) {
    char* content = buf + 4;
    char* sep = strchr(content, '|');
    if (sep != nullptr) {
      *sep = '\0';
      triggerNotification(1, content, sep + 1, 6000);
    } else {
      triggerNotification(1, "New Message", content, 6000);
    }
    triggerVibro(165, 180);
    playSound(SOUND_NOTIF);
  }
  else if (strncmp(buf, "CALL:", 5) == 0) {
    triggerNotification(2, "Incoming Call", buf + 5, 8000);
    triggerVibro(200, 450);
    playSound(SOUND_CALL);
  }
  else if (strncmp(buf, "SONG:", 5) == 0) {
    triggerNotification(3, "Now Playing", buf + 5, 5000);
    playSound(SOUND_CHIRP);
  }
  else if (strncmp(buf, "BAT:", 4) == 0) {
    int level = atoi(buf + 4);
    if (level > 0 && level <= 20) {
      char batMsg[32];
      snprintf(batMsg, sizeof(batMsg), "Phone at %d%%!", level);
      triggerNotification(4, "Low Battery", batMsg, 6000);
      triggerVibro(180, 250);
      playSound(SOUND_ANGRY);
    }
  }
  else if (strncmp(buf, "POMO:", 5) == 0) {
    int mins = atoi(buf + 5);
    bool started = false;
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (mins > 0) {
        sharedData.pomoActive    = true;
        sharedData.pomoStartTime = millis();
        sharedData.pomoTotalMs   = (unsigned long)mins * 60000UL;
        started = true;
      } else {
        sharedData.pomoActive = false;
      }
      xSemaphoreGive(dataMutex);
    }
    if (started) {
      triggerVibro(160, 150);
      playSound(SOUND_HAPPY);
    }
  }
  else if (strncmp(buf, "STUDY:", 6) == 0) {
    bool en = (atoi(buf + 6) > 0);
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      sharedData.studyMode = en;
      if (en) {
        sharedData.guardMode        = false;
        sharedData.remoteMoodActive = false;
      }
      xSemaphoreGive(dataMutex);
    }
    triggerVibro(160, 140);
    playSound(en ? SOUND_CURIOUS : SOUND_HAPPY);
  }
  else if (strncmp(buf, "GUARD:", 6) == 0) {
    bool en = (atoi(buf + 6) > 0);
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      sharedData.guardMode = en;
      if (en) {
        sharedData.studyMode        = false;
        sharedData.remoteMoodActive = false;
      }
      xSemaphoreGive(dataMutex);
    }
    if (en) {
      guardArmedAt    = millis();
      guardWarnUntil  = 0;
      guardAlarmUntil = 0;
      triggerNotification(1, "Security Mode", "Desk Guard Armed!", 2500);
      triggerVibro(190, 220);
      playSound(SOUND_GUARD_WARN);
    } else {
      guardWarnUntil  = 0;
      guardAlarmUntil = 0;
      triggerNotification(1, "Security Mode", "Desk Guard Off", 2500);
      playSound(SOUND_HAPPY);
    }
  }
  else if (strncmp(buf, "ALARM:", 6) == 0) {
    char* arg = buf + 6;
    if (strcasecmp(arg, "OFF") == 0) {
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        sharedData.alarmEnabled = false;
        sharedData.alarmRinging = false;
        xSemaphoreGive(dataMutex);
      }
      alarmPrefsDirty = true;
      triggerNotification(1, "Alarm Clock", "Alarm Disabled", 2500);
      playSound(SOUND_CHIRP);
    }
    else if (strcasecmp(arg, "STOP") == 0) {
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        sharedData.alarmRinging = false;
        xSemaphoreGive(dataMutex);
      }
      triggerNotification(1, "Good Morning!", "Alarm Stopped", 3000);
      playSound(SOUND_HAPPY);
    }
    else if (strcasecmp(arg, "TEST") == 0) {
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        sharedData.alarmRinging   = true;
        sharedData.alarmRingStart = millis();
        xSemaphoreGive(dataMutex);
      }
      lastAlarmSoundMs = 0;
    }
    else {
      int h = 0, m = 0;
      if (sscanf(arg, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60) {
        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
          sharedData.alarmEnabled = true;
          sharedData.alarmHour    = h;
          sharedData.alarmMinute  = m;
          xSemaphoreGive(dataMutex);
        }
        alarmPrefsDirty     = true;
        lastAlarmTriggerKey = -1;
        char msg[24];
        snprintf(msg, sizeof(msg), "Set for %02d:%02d", h, m);
        triggerNotification(1, "Alarm Set", msg, 3500);
        triggerVibro(160, 140);
        playSound(SOUND_HAPPY);
      }
    }
  }
  else if (strncmp(buf, "MOOD:", 5) == 0) {
    char* m = buf + 5;
    PetMood target = NORMAL;
    bool permanent = false;
    unsigned long dur = 8000;

    if (strcasecmp(m, "HAPPY") == 0)          target = HAPPY;
    else if (strcasecmp(m, "ANGRY") == 0)     target = ANGRY;
    else if (strcasecmp(m, "GRUDGE") == 0)    { target = GRUDGE;      dur = 12000; }
    else if (strcasecmp(m, "DIZZY") == 0)     target = DIZZY;
    else if (strcasecmp(m, "LOVE") == 0)      target = LOVE;
    else if (strcasecmp(m, "CURIOUS") == 0)   target = CURIOUS;
    else if (strcasecmp(m, "SURPRISED") == 0) target = SURPRISED;
    else if (strcasecmp(m, "BORED") == 0)     target = BORED;
    else if (strcasecmp(m, "SAD") == 0)       target = SAD;
    else if (strcasecmp(m, "EXCITED") == 0)   target = EXCITED;
    else if (strcasecmp(m, "GIGGLE") == 0)    { target = GIGGLE;      dur = 3500; }
    else if (strcasecmp(m, "YAWN") == 0)      { target = YAWN;        dur = 2600; }
    else if (strcasecmp(m, "SNEEZE") == 0)    { target = SNEEZE;      dur = 2400; }
    else if (strcasecmp(m, "HICCUP") == 0)    { target = HICCUP;      dur = 12000; }
    else if (strcasecmp(m, "FLY") == 0)       { target = FLY_CHASE;   dur = 4800; }
    else if (strcasecmp(m, "WINK") == 0)      { target = WINK;        dur = 1500; }
    else if (strcasecmp(m, "ALERT") == 0)     { target = GUARD_ALERT; dur = 5000; }
    else if (strcasecmp(m, "SLEEP") == 0)     { target = SLEEPING;    permanent = true; }
    else if (strcasecmp(m, "COOL") == 0)      { target = COOL;        permanent = true; }
    else if (strcasecmp(m, "STUDY") == 0)     { target = STUDY;       permanent = true; }
    else if (strcasecmp(m, "GUARD") == 0)     { target = GUARD;       permanent = true; }

    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      sharedData.remoteMoodActive    = (target != NORMAL);
      sharedData.remoteMoodPermanent = permanent;
      sharedData.remoteMood          = target;
      sharedData.remoteMoodStart     = millis();
      sharedData.remoteMoodDuration  = dur;
      xSemaphoreGive(dataMutex);
    }

    if (target == HAPPY || target == COOL || target == WINK || target == EXCITED) playSound(SOUND_HAPPY);
    else if (target == LOVE)        playSound(SOUND_LOVE);
    else if (target == ANGRY || target == GRUDGE) playSound(SOUND_ANGRY);
    else if (target == DIZZY)       playSound(SOUND_DIZZY);
    else if (target == CURIOUS)     playSound(SOUND_CURIOUS);
    else if (target == SURPRISED)   playSound(SOUND_SURPRISED);
    else if (target == GIGGLE)      playSound(SOUND_GIGGLE);
    else if (target == YAWN)        playSound(SOUND_YAWN);
    else if (target == SAD)         playSound(SOUND_SAD);
    else if (target == GUARD)       playSound(SOUND_GUARD_WARN);
    else if (target == GUARD_ALERT) playSound(SOUND_ALARM);
  }
  else {
    triggerNotification(1, "Note", buf, 6000);
    triggerVibro(160, 150);
    playSound(SOUND_NOTIF);
  }

  wsPushImmediate = true;
}

String escapeJsonStr(const String& in) {
  String out;
  out.reserve(in.length() + 4);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((uint8_t)c >= 0x20) {
      out += c;
    }
  }
  return out;
}

bool endsWithBin(const String& name) {
  String lower = name;
  lower.toLowerCase();
  return lower.endsWith(".bin");
}

// ================= هندلر ارتباط زنده WebSocket (پورت 81) =================
void onWebSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  if (otaInProgress) return;
  if (type == WStype_CONNECTED) {
    char jsonBuf[576];
    buildStatusJson(jsonBuf, sizeof(jsonBuf));
    webSocket.sendTXT(num, jsonBuf);
  } else if (type == WStype_TEXT && length > 0) {
    char cmdBuf[96];
    size_t copyLen = min(length, sizeof(cmdBuf) - 1);
    memcpy(cmdBuf, payload, copyLen);
    cmdBuf[copyLen] = '\0';
    handleBleCommand(cmdBuf);
  }
}

// ================= هندلرهای وب‌سرور، PWA، Captive Portal و Web OTA =================
void handleCaptiveRedirect() {
  bool inPortal = false;
  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    inPortal = sharedData.portalActive;
    xSemaphoreGive(dataMutex);
  }
  if (inPortal) {
    webServer.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/wifi", true);
    webServer.send(302, "text/plain", "");
  } else {
    webServer.send(404, "text/plain", "Not Found");
  }
}

void setupWebServerRoutes() {
  webServer.on("/", HTTP_GET, []() {
    bool onlyPortal = false;
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      onlyPortal = sharedData.portalActive && !sharedData.wifiConnected;
      xSemaphoreGive(dataMutex);
    }
    if (onlyPortal) webServer.send_P(200, "text/html", WIFI_PORTAL_HTML);
    else            webServer.send_P(200, "text/html", WEB_DASHBOARD_HTML);
  });

  webServer.on("/manifest.json", HTTP_GET, []() {
    webServer.send_P(200, "application/manifest+json", PWA_MANIFEST_JSON);
  });
  webServer.on("/icon.svg", HTTP_GET, []() {
    webServer.send_P(200, "image/svg+xml", PWA_ICON_SVG);
  });

  webServer.on("/cmd", HTTP_GET, []() {
    if (webServer.hasArg("c")) {
      String cmd = webServer.arg("c");
      handleBleCommand(cmd.c_str());
      webServer.send(200, "text/plain", "OK");
    } else {
      webServer.send(400, "text/plain", "Missing cmd");
    }
  });

  webServer.on("/status", HTTP_GET, []() {
    char jsonBuf[576];
    buildStatusJson(jsonBuf, sizeof(jsonBuf));
    webServer.send(200, "application/json", jsonBuf);
  });

  webServer.on("/wifi", HTTP_GET, []() {
    webServer.send_P(200, "text/html", WIFI_PORTAL_HTML);
  });

  webServer.on("/scan", HTTP_GET, []() {
    wifiScanBusy = true;
    int n = WiFi.scanNetworks(false, false);
    String json = "[";
    int added = 0;
    for (int i = 0; i < n && added < 12; i++) {
      String s = WiFi.SSID(i);
      if (s.length() == 0) continue;
      if (added > 0) json += ",";
      json += "{\"ssid\":\"" + escapeJsonStr(s) + "\",\"rssi\":" + String(WiFi.RSSI(i)) +
              ",\"enc\":" + (WiFi.encryptionType(i) != WIFI_AUTH_OPEN ? "true" : "false") + "}";
      added++;
    }
    json += "]";
    WiFi.scanDelete();
    wifiScanBusy = false;
    webServer.send(200, "application/json", json);
  });

  webServer.on("/wifi/save", HTTP_POST, []() {
    if (!webServer.hasArg("ssid") || webServer.arg("ssid").length() == 0) {
      webServer.send(400, "text/plain", "Missing SSID");
      return;
    }
    String newSsid = webServer.arg("ssid");
    String newPass = webServer.hasArg("pass") ? webServer.arg("pass") : "";
    String newSip  = webServer.hasArg("sip")  ? webServer.arg("sip")  : "";
    String newSgw  = webServer.hasArg("sgw")  ? webServer.arg("sgw")  : "";

    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
      strncpy(sharedData.wifiSsid,    newSsid.c_str(), sizeof(sharedData.wifiSsid) - 1);
      sharedData.wifiSsid[sizeof(sharedData.wifiSsid) - 1] = '\0';
      strncpy(sharedData.wifiPass,    newPass.c_str(), sizeof(sharedData.wifiPass) - 1);
      sharedData.wifiPass[sizeof(sharedData.wifiPass) - 1] = '\0';
      strncpy(sharedData.staticIpStr, newSip.c_str(),  sizeof(sharedData.staticIpStr) - 1);
      sharedData.staticIpStr[sizeof(sharedData.staticIpStr) - 1] = '\0';
      strncpy(sharedData.staticGwStr, newSgw.c_str(),  sizeof(sharedData.staticGwStr) - 1);
      sharedData.staticGwStr[sizeof(sharedData.staticGwStr) - 1] = '\0';
      xSemaphoreGive(dataMutex);
    }
    wifiPrefsDirty         = true;
    wifiReconnectRequested = true;
    webServer.send(200, "text/plain", "SAVED");
  });

  webServer.on("/wifi/reset", HTTP_POST, []() {
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
      sharedData.wifiSsid[0]    = '\0';
      sharedData.wifiPass[0]    = '\0';
      sharedData.staticIpStr[0] = '\0';
      sharedData.staticGwStr[0] = '\0';
      xSemaphoreGive(dataMutex);
    }
    wifiPrefsDirty       = true;
    forcePortalRequested = true;
    webServer.send(200, "text/plain", "RESET");
  });

  webServer.on("/generate_204",        HTTP_GET, handleCaptiveRedirect);
  webServer.on("/hotspot-detect.html", HTTP_GET, handleCaptiveRedirect);
  webServer.on("/fwlink",              HTTP_GET, handleCaptiveRedirect);
  webServer.on("/connecttest.txt",     HTTP_GET, handleCaptiveRedirect);
  webServer.onNotFound(handleCaptiveRedirect);

  webServer.on("/ota", HTTP_GET, []() {
    if (!webServer.authenticate(OTA_USER, OTA_PASS)) {
      return webServer.requestAuthentication(BASIC_AUTH, "DeskPet-S3 Secure OTA");
    }
    webServer.send_P(200, "text/html", OTA_PAGE_HTML);
  });

  webServer.on("/update", HTTP_POST,
    []() {
      if (!webServer.authenticate(OTA_USER, OTA_PASS)) {
        return webServer.requestAuthentication(BASIC_AUTH, "DeskPet-S3 Secure OTA");
      }
      bool ok = otaAuthOk && otaValidBinary && !Update.hasError();
      webServer.sendHeader("Connection", "close");
      if (ok) {
        webServer.send(200, "text/plain", "OK");
        otaProgressPct = 100;
        delay(500);
        ESP.restart();
      } else {
        const char* err = (otaErrorMsg[0] != '\0') ? otaErrorMsg : Update.errorString();
        webServer.send(400, "text/plain", err);
        otaInProgress = false;
      }
    },
    []() {
      HTTPUpload& upload = webServer.upload();

      if (upload.status == UPLOAD_FILE_START) {
        otaAuthOk      = webServer.authenticate(OTA_USER, OTA_PASS);
        otaValidBinary = false;
        otaFirstChunk  = true;
        otaWritten     = 0;
        otaProgressPct = 0;
        otaErrorMsg[0] = '\0';

        if (!otaAuthOk) {
          strncpy(otaErrorMsg, "Unauthorized", sizeof(otaErrorMsg) - 1);
          return;
        }
        if (!endsWithBin(upload.filename)) {
          strncpy(otaErrorMsg, "Only .bin firmware files allowed", sizeof(otaErrorMsg) - 1);
          return;
        }

        size_t reqSize = UPDATE_SIZE_UNKNOWN;
        if (webServer.hasArg("size")) {
          long s = webServer.arg("size").toInt();
          if (s > 0) reqSize = (size_t)s;
        }
        otaExpectedSize = reqSize;
        otaInProgress   = true;

        webSocket.disconnect();
        delay(50);

        if (!Update.begin(reqSize, U_FLASH)) {
          strncpy(otaErrorMsg, Update.errorString(), sizeof(otaErrorMsg) - 1);
          otaInProgress = false;
          return;
        }
        otaValidBinary = true;
      }
      else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!otaAuthOk || !otaValidBinary) return;

        if (otaFirstChunk && upload.currentSize > 0) {
          otaFirstChunk = false;
          if (upload.buf[0] != 0xE9) {
            otaValidBinary = false;
            strncpy(otaErrorMsg, "Invalid ESP32 .bin header (0xE9 mismatch)", sizeof(otaErrorMsg) - 1);
            Update.abort();
            return;
          }
        }

        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
          otaValidBinary = false;
          strncpy(otaErrorMsg, Update.errorString(), sizeof(otaErrorMsg) - 1);
          Update.abort();
          return;
        }

        otaWritten += upload.currentSize;
        if (otaExpectedSize != UPDATE_SIZE_UNKNOWN && otaExpectedSize > 0) {
          otaProgressPct = constrain((int)((otaWritten * 100UL) / otaExpectedSize), 0, 99);
        } else {
          otaProgressPct = (otaProgressPct + 3) % 95;
        }
      }
      else if (upload.status == UPLOAD_FILE_END) {
        if (!otaAuthOk || !otaValidBinary) return;
        if (!Update.end(true)) {
          otaValidBinary = false;
          strncpy(otaErrorMsg, Update.errorString(), sizeof(otaErrorMsg) - 1);
        } else {
          otaProgressPct = 100;
        }
      }
      else if (upload.status == UPLOAD_FILE_ABORTED) {
        Update.abort();
        otaValidBinary = false;
        otaInProgress  = false;
        strncpy(otaErrorMsg, "Upload aborted", sizeof(otaErrorMsg) - 1);
      }
    }
  );
}

// ================= تسک صدا =================
void soundTask(void* parameter) {
  uint8_t effect;
  for (;;) {
    if (xQueueReceive(soundQueue, &effect, portMAX_DELAY) == pdTRUE) {
      if (otaInProgress) {
        noTone(BUZZER_PIN);
        continue;
      }
      switch (effect) {
        case SOUND_BOOT:
          tone(BUZZER_PIN, 523);  vTaskDelay(pdMS_TO_TICKS(75));
          tone(BUZZER_PIN, 659);  vTaskDelay(pdMS_TO_TICKS(75));
          tone(BUZZER_PIN, 784);  vTaskDelay(pdMS_TO_TICKS(75));
          tone(BUZZER_PIN, 1046); vTaskDelay(pdMS_TO_TICKS(120));
          noTone(BUZZER_PIN);
          break;

        case SOUND_HAPPY:
          for (int f = 850; f <= 1450; f += 150) {
            tone(BUZZER_PIN, f);
            vTaskDelay(pdMS_TO_TICKS(30));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_EAT:
          for (int i = 0; i < 3; i++) {
            tone(BUZZER_PIN, 520 + i * 110); vTaskDelay(pdMS_TO_TICKS(45));
            tone(BUZZER_PIN, 860 + i * 120); vTaskDelay(pdMS_TO_TICKS(45));
            noTone(BUZZER_PIN);              vTaskDelay(pdMS_TO_TICKS(70));
          }
          break;

        case SOUND_COFFEE:
          tone(BUZZER_PIN, 660);  vTaskDelay(pdMS_TO_TICKS(55));
          tone(BUZZER_PIN, 880);  vTaskDelay(pdMS_TO_TICKS(55));
          tone(BUZZER_PIN, 1175); vTaskDelay(pdMS_TO_TICKS(65));
          tone(BUZZER_PIN, 1568); vTaskDelay(pdMS_TO_TICKS(110));
          noTone(BUZZER_PIN);
          break;

        case SOUND_LOVE:
          tone(BUZZER_PIN, 880);  vTaskDelay(pdMS_TO_TICKS(70));
          tone(BUZZER_PIN, 1175); vTaskDelay(pdMS_TO_TICKS(70));
          tone(BUZZER_PIN, 1568); vTaskDelay(pdMS_TO_TICKS(130));
          noTone(BUZZER_PIN);
          break;

        case SOUND_PURR:
          for (int i = 0; i < 6; i++) {
            tone(BUZZER_PIN, 135 + (i % 2) * 20);
            vTaskDelay(pdMS_TO_TICKS(32));
            noTone(BUZZER_PIN);
            vTaskDelay(pdMS_TO_TICKS(14));
          }
          break;

        case SOUND_GIGGLE:
          for (int i = 0; i < 4; i++) {
            int base = 950 + i * 90;
            tone(BUZZER_PIN, base);       vTaskDelay(pdMS_TO_TICKS(35));
            tone(BUZZER_PIN, base + 320); vTaskDelay(pdMS_TO_TICKS(40));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_SNEEZE:
          tone(BUZZER_PIN, 750);  vTaskDelay(pdMS_TO_TICKS(65));
          tone(BUZZER_PIN, 1650); vTaskDelay(pdMS_TO_TICKS(45));
          for (int f = 1400; f >= 350; f -= 175) {
            tone(BUZZER_PIN, f);
            vTaskDelay(pdMS_TO_TICKS(20));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_YAWN:
          for (int f = 680; f >= 240; f -= 20) {
            tone(BUZZER_PIN, f);
            vTaskDelay(pdMS_TO_TICKS(30));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_HICCUP:
          tone(BUZZER_PIN, 620);  vTaskDelay(pdMS_TO_TICKS(25));
          tone(BUZZER_PIN, 1380); vTaskDelay(pdMS_TO_TICKS(40));
          noTone(BUZZER_PIN);
          break;

        case SOUND_SAD:
          for (int f = 540; f >= 340; f -= 25) {
            tone(BUZZER_PIN, f);
            vTaskDelay(pdMS_TO_TICKS(35));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_CURIOUS:
          for (int freq = 620; freq <= 1180; freq += 95) {
            tone(BUZZER_PIN, freq);
            vTaskDelay(pdMS_TO_TICKS(25));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_SURPRISED:
          tone(BUZZER_PIN, 1400); vTaskDelay(pdMS_TO_TICKS(45));
          tone(BUZZER_PIN, 1920); vTaskDelay(pdMS_TO_TICKS(80));
          noTone(BUZZER_PIN);
          break;

        case SOUND_NOTIF:
          tone(BUZZER_PIN, 1046); vTaskDelay(pdMS_TO_TICKS(60));
          tone(BUZZER_PIN, 1568); vTaskDelay(pdMS_TO_TICKS(95));
          noTone(BUZZER_PIN);
          break;

        case SOUND_CALL:
          for (int i = 0; i < 2; i++) {
            tone(BUZZER_PIN, 1200); vTaskDelay(pdMS_TO_TICKS(75));
            tone(BUZZER_PIN, 1500); vTaskDelay(pdMS_TO_TICKS(90));
            noTone(BUZZER_PIN);     vTaskDelay(pdMS_TO_TICKS(45));
          }
          break;

        case SOUND_POMO_DONE:
          tone(BUZZER_PIN, 587);  vTaskDelay(pdMS_TO_TICKS(95));
          tone(BUZZER_PIN, 784);  vTaskDelay(pdMS_TO_TICKS(95));
          tone(BUZZER_PIN, 1046); vTaskDelay(pdMS_TO_TICKS(185));
          noTone(BUZZER_PIN);
          break;

        case SOUND_DIZZY:
          for (int freq = 860; freq >= 260; freq -= 50) {
            tone(BUZZER_PIN, freq);
            vTaskDelay(pdMS_TO_TICKS(22));
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_ANGRY:
          tone(BUZZER_PIN, 230); vTaskDelay(pdMS_TO_TICKS(110));
          tone(BUZZER_PIN, 175); vTaskDelay(pdMS_TO_TICKS(165));
          noTone(BUZZER_PIN);
          break;

        case SOUND_GUARD_WARN:
          tone(BUZZER_PIN, 1600); vTaskDelay(pdMS_TO_TICKS(55));
          tone(BUZZER_PIN, 2100); vTaskDelay(pdMS_TO_TICKS(65));
          noTone(BUZZER_PIN);
          break;

        case SOUND_ALARM:
          for (int i = 0; i < 3; i++) {
            for (int f = 1100; f <= 2200; f += 220) {
              tone(BUZZER_PIN, f);
              vTaskDelay(pdMS_TO_TICKS(22));
            }
            for (int f = 2200; f >= 1100; f -= 220) {
              tone(BUZZER_PIN, f);
              vTaskDelay(pdMS_TO_TICKS(22));
            }
          }
          noTone(BUZZER_PIN);
          break;

        case SOUND_CLOCK_ALARM:
          for (int burst = 0; burst < 2; burst++) {
            for (int i = 0; i < 6; i++) {
              tone(BUZZER_PIN, (i % 2 == 0) ? 1400 : 1900);
              vTaskDelay(pdMS_TO_TICKS(55));
            }
            noTone(BUZZER_PIN);
            vTaskDelay(pdMS_TO_TICKS(140));
          }
          break;

        case SOUND_CHIRP: {
          int f1 = random(760, 1200);
          tone(BUZZER_PIN, f1);       vTaskDelay(pdMS_TO_TICKS(40));
          tone(BUZZER_PIN, f1 + 290); vTaskDelay(pdMS_TO_TICKS(45));
          noTone(BUZZER_PIN);
          break;
        }
      }
    }
  }
}

// ================= تسک شبکه: Wi-Fi/هات‌اسپات، WebSocket زنده، Captive Portal، OTA و Open-Meteo =================
void startCaptivePortal(bool& portalRunning) {
  if (portalRunning) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_PORTAL_SSID);
  IPAddress apIP = WiFi.softAPIP();
  dnsServer.start(53, "*", apIP);
  portalRunning = true;

  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    sharedData.portalActive = true;
    strncpy(sharedData.apIpStr, apIP.toString().c_str(), sizeof(sharedData.apIpStr) - 1);
    sharedData.apIpStr[sizeof(sharedData.apIpStr) - 1] = '\0';
    xSemaphoreGive(dataMutex);
  }
  triggerNotification(1, "WiFi Setup AP", AP_PORTAL_SSID, 5000);
}

void stopCaptivePortal(bool& portalRunning) {
  if (!portalRunning) return;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  portalRunning = false;

  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    sharedData.portalActive = false;
    xSemaphoreGive(dataMutex);
  }
}

bool applyWifiConfigAndBegin(const char* ssid, const char* pass, const char* sipStr, const char* sgwStr, bool allowStatic) {
  bool usedStatic = false;
  if (allowStatic && sipStr[0] != '\0' && sgwStr[0] != '\0') {
    IPAddress lip, gw, sub(255, 255, 255, 0), dns1(8, 8, 8, 8), dns2(1, 1, 1, 1);
    if (lip.fromString(sipStr) && gw.fromString(sgwStr)) {
      WiFi.config(lip, gw, sub, dns1, dns2);
      usedStatic = true;
    }
  } else if (!allowStatic) {
    WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE);
  }
  WiFi.setHostname("deskpet");
  WiFi.begin(ssid, pass);
  return usedStatic;
}

void networkTask(void* parameter) {
  char curSsid[33] = "";
  char curPass[65] = "";
  char curSip[18]  = "";
  char curSgw[18]  = "";
  bool ecoMode     = false;

  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    strncpy(curSsid, sharedData.wifiSsid, sizeof(curSsid) - 1);
    strncpy(curPass, sharedData.wifiPass, sizeof(curPass) - 1);
    strncpy(curSip,  sharedData.staticIpStr, sizeof(curSip) - 1);
    strncpy(curSgw,  sharedData.staticGwStr, sizeof(curSgw) - 1);
    ecoMode = sharedData.powerSaveMode;
    xSemaphoreGive(dataMutex);
  }

  bool portalRunning     = false;
  bool ntpStarted        = false;
  bool mdnsStarted       = false;
  bool announcedIp       = false;
  bool weatherLoaded     = false;
  bool weatherAttempted  = false;
  bool tryingStaticIp    = false;
  bool staticFallbackHit = false;

  unsigned long disconnectSince    = millis();
  unsigned long lastWifiRetry      = 0;
  unsigned long lastWeatherAttempt = 0;
  unsigned long weatherInterval    = 5000;
  unsigned long lastTimeUpdate     = 0;
  unsigned long lastWsBroadcast    = 0;

  vTaskDelay(pdMS_TO_TICKS(1500));

  if (strlen(curSsid) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.setTxPower(WIFI_POWER_15dBm);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(ecoMode ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM);
    tryingStaticIp = applyWifiConfigAndBegin(curSsid, curPass, curSip, curSgw, true);
    lastWifiRetry  = millis();
  } else {
    startCaptivePortal(portalRunning);
  }

  vTaskDelay(pdMS_TO_TICKS(100));
  setupWebServerRoutes();
  webServer.begin();
  webSocket.begin();
  webSocket.onEvent(onWebSocketEvent);

  for (;;) {
    unsigned long now = millis();

    if (portalRunning) {
      dnsServer.processNextRequest();
    }
    webServer.handleClient();

    if (otaInProgress) {
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }

    webSocket.loop();

    if (webSocket.connectedClients() > 0 && (wsPushImmediate || (now - lastWsBroadcast >= 600))) {
      wsPushImmediate = false;
      lastWsBroadcast = now;
      char jsonBuf[576];
      buildStatusJson(jsonBuf, sizeof(jsonBuf));
      webSocket.broadcastTXT(jsonBuf);
    }

    if (powerSaveApplyNet) {
      powerSaveApplyNet = false;
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        ecoMode = sharedData.powerSaveMode;
        xSemaphoreGive(dataMutex);
      }
      WiFi.setSleep(ecoMode ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM);
    }

    if (forcePortalRequested) {
      forcePortalRequested = false;
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        strncpy(curSsid, sharedData.wifiSsid, sizeof(curSsid) - 1);
        strncpy(curPass, sharedData.wifiPass, sizeof(curPass) - 1);
        strncpy(curSip,  sharedData.staticIpStr, sizeof(curSip) - 1);
        strncpy(curSgw,  sharedData.staticGwStr, sizeof(curSgw) - 1);
        xSemaphoreGive(dataMutex);
      }
      if (strlen(curSsid) == 0) WiFi.disconnect(false);
      startCaptivePortal(portalRunning);
    }

    if (wifiReconnectRequested) {
      wifiReconnectRequested = false;
      vTaskDelay(pdMS_TO_TICKS(350));
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        strncpy(curSsid, sharedData.wifiSsid, sizeof(curSsid) - 1);
        strncpy(curPass, sharedData.wifiPass, sizeof(curPass) - 1);
        strncpy(curSip,  sharedData.staticIpStr, sizeof(curSip) - 1);
        strncpy(curSgw,  sharedData.staticGwStr, sizeof(curSgw) - 1);
        xSemaphoreGive(dataMutex);
      }
      if (strlen(curSsid) > 0) {
        WiFi.disconnect(false);
        staticFallbackHit = false;
        tryingStaticIp    = applyWifiConfigAndBegin(curSsid, curPass, curSip, curSgw, true);
        lastWifiRetry     = now;
        disconnectSince   = now;
        announcedIp       = false;
      }
    }

    if (now - lastTimeUpdate >= 1000) {
      lastTimeUpdate = now;
      struct tm timeinfo;
      if (getLocalTime(&timeinfo, 10)) {
        char buff[8];
        strftime(buff, sizeof(buff), "%H:%M", &timeinfo);
        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
          strncpy(sharedData.timeStr, buff, sizeof(sharedData.timeStr) - 1);
          sharedData.timeStr[sizeof(sharedData.timeStr) - 1] = '\0';
          sharedData.currentHour   = timeinfo.tm_hour;
          sharedData.currentMinute = timeinfo.tm_min;
          sharedData.timeSynced    = true;

          int dayKey = (timeinfo.tm_yday * 1440) + (timeinfo.tm_hour * 60) + timeinfo.tm_min;
          if (sharedData.alarmEnabled && !sharedData.alarmRinging &&
              timeinfo.tm_hour == sharedData.alarmHour &&
              timeinfo.tm_min  == sharedData.alarmMinute &&
              dayKey != lastAlarmTriggerKey) {
            lastAlarmTriggerKey       = dayKey;
            sharedData.alarmRinging   = true;
            sharedData.alarmRingStart = millis();
            lastAlarmSoundMs          = 0;
          }
          xSemaphoreGive(dataMutex);
        }
      }
    }

    bool connected = (WiFi.status() == WL_CONNECTED);

    if (!connected) {
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (sharedData.wifiConnected) {
          disconnectSince = now;
          announcedIp     = false;
        }
        sharedData.wifiConnected = false;
        xSemaphoreGive(dataMutex);
      }

      if (tryingStaticIp && !staticFallbackHit && (now - disconnectSince >= 12000UL)) {
        staticFallbackHit = true;
        tryingStaticIp    = false;
        WiFi.disconnect(false);
        applyWifiConfigAndBegin(curSsid, curPass, "", "", false);
        lastWifiRetry = now;
      }

      unsigned long portalWait = announcedIp ? 45000UL : 20000UL;
      if (!portalRunning && (now - disconnectSince >= portalWait)) {
        startCaptivePortal(portalRunning);
      }

      if (strlen(curSsid) > 0 && !wifiScanBusy && (now - lastWifiRetry >= 20000UL)) {
        lastWifiRetry = now;
        applyWifiConfigAndBegin(curSsid, curPass, curSip, curSgw, !staticFallbackHit);
      }

      vTaskDelay(pdMS_TO_TICKS(15));
      continue;
    }

    if (portalRunning) {
      stopCaptivePortal(portalRunning);
    }

    String ip = WiFi.localIP().toString();
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      sharedData.wifiConnected = true;
      strncpy(sharedData.ipStr, ip.c_str(), sizeof(sharedData.ipStr) - 1);
      sharedData.ipStr[sizeof(sharedData.ipStr) - 1] = '\0';
      xSemaphoreGive(dataMutex);
    }

    if (!ntpStarted) {
      configTime(gmtOffset_sec, daylightOffset, ntpServer);
      ntpStarted = true;
    }

    if (!mdnsStarted) {
      if (MDNS.begin("deskpet")) {
        MDNS.addService("http", "tcp", 80);
        MDNS.addService("ws", "tcp", 81);
        mdnsStarted = true;
      }
    }

    if (!announcedIp) {
      announcedIp = true;
      Serial.printf("PWA Ready: http://deskpet.local  |  http://%s\n", ip.c_str());
      triggerNotification(1, "deskpet.local", ip.c_str(), 5000);
    }

    if (!weatherAttempted || (now - lastWeatherAttempt >= weatherInterval)) {
      weatherAttempted   = true;
      lastWeatherAttempt = now;

      WiFiClient client;
      HTTPClient http;
      char url[160];
      snprintf(url, sizeof(url),
               "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f&current=temperature_2m,weather_code",
               cityLat, cityLon);

      http.setConnectTimeout(6000);
      http.setTimeout(6000);
      http.setReuse(false);

      if (http.begin(client, url)) {
        int httpCode = http.GET();
        if (httpCode == HTTP_CODE_OK) {
          String payload = http.getString();
          JsonDocument doc;
          if (!deserializeJson(doc, payload)) {
            float temp = doc["current"]["temperature_2m"] | 22.0f;
            int wCode  = doc["current"]["weather_code"] | 0;
            int roundedTemp = (int)round(temp);

            const char* weatherMain = "Clear";
            if (wCode >= 1 && wCode <= 3) weatherMain = "Clouds";
            else if (wCode == 45 || wCode == 48) weatherMain = "Clouds";
            else if ((wCode >= 51 && wCode <= 67) || (wCode >= 80 && wCode <= 82)) weatherMain = "Rain";
            else if ((wCode >= 71 && wCode <= 77) || wCode == 85 || wCode == 86) weatherMain = "Snow";
            else if (wCode >= 95) weatherMain = "Thunderstorm";

            if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
              strncpy(sharedData.weather, weatherMain, sizeof(sharedData.weather) - 1);
              sharedData.weather[sizeof(sharedData.weather) - 1] = '\0';
              snprintf(sharedData.tempStr, sizeof(sharedData.tempStr), "%dC", roundedTemp);
              sharedData.tempVal = roundedTemp;
              xSemaphoreGive(dataMutex);
            }
            weatherLoaded   = true;
            weatherInterval = 600000;
          } else {
            weatherInterval = weatherLoaded ? 60000 : 8000;
          }
        } else {
          weatherInterval = weatherLoaded ? 60000 : 8000;
        }
        http.end();
      }
    }

    vTaskDelay(pdMS_TO_TICKS(12));
  }
}

// ================= توابع رسم گرافیک OLED =================
void drawOtaScreen(int pct) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(16, 8);
  display.print("SECURE WEB OTA");

  display.drawRoundRect(10, 26, 108, 14, 3, SSD1306_WHITE);
  int fillW = constrain(map(pct, 0, 100, 0, 104), 0, 104);
  display.fillRect(12, 28, fillW, 10, SSD1306_WHITE);

  char pctBuf[12];
  snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
  display.setCursor(54, 46);
  display.print(pctBuf);

  display.setCursor(14, 56);
  display.print("DO NOT POWER OFF");
  display.display();
}

void drawTopBar(const struct SharedData& data) {
  display.setTextSize(1);
  display.setTextWrap(false);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.print(data.timeStr);

  if (data.portalActive && !data.wifiConnected) {
    display.setCursor(33, 0);
    display.print("AP");
  } else if (data.wifiConnected) {
    display.fillCircle(37, 3, 2, SSD1306_WHITE);
  } else {
    display.drawCircle(37, 3, 2, SSD1306_WHITE);
  }

  if (data.guardMode) {
    display.fillRect(55, 1, 7, 4, SSD1306_WHITE);
    display.fillTriangle(55, 5, 61, 5, 58, 7, SSD1306_WHITE);
  } else if (data.studyMode) {
    display.setCursor(55, 0);
    display.print("STD");
  }

  if (data.alarmEnabled) {
    display.fillCircle(78, 3, 2, SSD1306_WHITE);
    display.fillRect(75, 4, 7, 2, SSD1306_WHITE);
    display.drawPixel(78, 6, SSD1306_WHITE);
  }

  if (data.stats.fullness < 22.0f && ((millis() / 500) % 2 == 0)) {
    display.setCursor(84, 0);
    display.print("!");
  }

  if (data.batteryMonActive) {
    bool blinkEmpty = (data.batteryPercent <= 15 && ((millis() / 400) % 2 == 0));
    if (!blinkEmpty) {
      display.drawRect(91, 0, 11, 7, SSD1306_WHITE);
      display.fillRect(102, 2, 2, 3, SSD1306_WHITE);
      int barW = constrain(map(data.batteryPercent, 0, 100, 0, 7), 0, 7);
      if (barW > 0) display.fillRect(93, 2, barW, 3, SSD1306_WHITE);
    }
  }

  if (data.tempStr[0] != '\0') {
    int textWidth = strlen(data.tempStr) * 6;
    display.setCursor(SCREEN_WIDTH - textWidth, 0);
    display.print(data.tempStr);
  }
}

void drawWeatherEffect(const struct SharedData& data) {
  if (strcmp(data.weather, "Rain") == 0 ||
      strcmp(data.weather, "Drizzle") == 0 ||
      strcmp(data.weather, "Thunderstorm") == 0) {
    for (int i = 0; i < 6; i++) {
      int rx = random(0, 128);
      int ry = random(12, 60);
      display.drawLine(rx, ry, rx - 2, ry + 5, SSD1306_WHITE);
    }
  } else if (strcmp(data.weather, "Snow") == 0) {
    for (int i = 0; i < 8; i++) {
      int sx = random(0, 128);
      int sy = random(12, 62);
      display.fillCircle(sx, sy, 1, SSD1306_WHITE);
    }
  } else if (data.tempStr[0] != '\0' && data.tempVal >= 32) {
    int dropY = 16 + ((millis() / 180) % 10);
    display.fillCircle(116, dropY + 3, 2, SSD1306_WHITE);
    display.fillTriangle(114, dropY + 2, 118, dropY + 2, 116, dropY - 2, SSD1306_WHITE);
  }
}

void drawMorphingEyes(PetMood mood, int ox, int oy, uint8_t blinkState, bool isSleepyNight,
                      unsigned long moodElapsed, bool isNotifCompact) {
  float tWL = 32.0f, tWR = 32.0f;
  float tHL = 34.0f, tHR = 34.0f;
  float tYL = 18.0f, tYR = 18.0f;
  float tRadL = 7.0f, tRadR = 7.0f;
  float tTopLid = 0.0f;
  float tAngry  = 0.0f;
  float tSad    = 0.0f;

  int jitterX = 0, jitterY = 0;
  float morphSpeed = (petStats.energy < 25.0f) ? 0.16f : 0.24f;

  if (isNotifCompact) {
    tHL = 16.0f; tHR = 16.0f;
    tYL = 12.0f; tYR = 12.0f;
    tRadL = 5.0f; tRadR = 5.0f;
    morphSpeed = 0.35f;
  } else {
    switch (mood) {
      case SLEEPING: {
        float breathY = sinf(millis() / 1100.0f) * 1.5f;
        bool stirred  = (millis() < knockStirUntil);

        if (stirred) {
          tHL = 12.0f; tHR = 12.0f;
          tYL = 31.0f; tYR = 31.0f;
          tRadL = 4.0f; tRadR = 4.0f;
          morphSpeed = 0.28f;
        } else {
          tHL = 3.0f; tHR = 3.0f;
          tYL = 36.0f + breathY;
          tYR = 36.0f + breathY;
          tRadL = 1.0f; tRadR = 1.0f;
          morphSpeed = 0.14f;
        }
        ox = 0; oy = 0;
        break;
      }
      case DOZING: {
        unsigned long phase = moodElapsed % 3500;
        float dh = (phase < 2600) ? (float)map(phase, 0, 2600, 22, 3) : 34.0f;
        tHL = dh; tHR = dh;
        tYL = 35.0f - (dh * 0.5f);
        tYR = 35.0f - (dh * 0.5f);
        tRadL = 4.0f; tRadR = 4.0f;
        ox = 0; oy = 0;
        morphSpeed = 0.28f;
        break;
      }
      case BORED: {
        float breathY = sinf(millis() / 900.0f) * 1.0f;
        tHL = 22.0f; tHR = 22.0f;
        tYL = 24.0f + breathY; tYR = 24.0f + breathY;
        tRadL = 6.0f; tRadR = 6.0f;
        tTopLid = 10.0f;
        break;
      }
      case GRUDGE: {
        tHL = 22.0f; tHR = 22.0f;
        tYL = 24.0f; tYR = 24.0f;
        tRadL = 5.0f; tRadR = 5.0f;
        tTopLid = 6.0f;
        tAngry  = 8.0f;
        ox = -12;
        oy = 2;
        morphSpeed = 0.18f;
        break;
      }
      case FOCUSED: {
        tHL = 24.0f; tHR = 24.0f;
        tYL = 16.0f; tYR = 16.0f;
        tRadL = 5.0f; tRadR = 5.0f;
        tTopLid = 4.0f;
        break;
      }
      case ANGRY: {
        jitterX = random(-1, 2);
        jitterY = random(-1, 2);
        tHL = 28.0f; tHR = 28.0f;
        tYL = 22.0f; tYR = 22.0f;
        tRadL = 6.0f; tRadR = 6.0f;
        tAngry = 15.0f;
        ox = 0; oy = 0;
        morphSpeed = 0.30f;
        break;
      }
      case SAD: {
        jitterY = ((millis() / 160) % 2 == 0) ? 0 : 1;
        tHL = 24.0f; tHR = 24.0f;
        tYL = 24.0f; tYR = 24.0f;
        tRadL = 7.0f; tRadR = 7.0f;
        tSad = 13.0f;
        ox = 0; oy = 0;
        break;
      }
      case CURIOUS: {
        if (curiousTiltRight) {
          tWL = 26.0f; tHL = 20.0f; tYL = 26.0f; tRadL = 6.0f;
          tWR = 36.0f; tHR = 36.0f; tYR = 16.0f; tRadR = 9.0f;
        } else {
          tWL = 36.0f; tHL = 36.0f; tYL = 16.0f; tRadL = 9.0f;
          tWR = 26.0f; tHR = 20.0f; tYR = 26.0f; tRadR = 6.0f;
        }
        break;
      }
      case LOOK_UP: {
        tHL = 26.0f; tHR = 26.0f;
        tYL = 12.0f; tYR = 12.0f;
        tRadL = 8.0f; tRadR = 8.0f;
        ox = 0; oy = 0;
        break;
      }
      case EXCITED: {
        float bounce = ((millis() / 160) % 2 == 0) ? 0.0f : -2.0f;
        tWL = 36.0f; tWR = 36.0f;
        tHL = 36.0f; tHR = 36.0f;
        tYL = 16.0f + bounce; tYR = 16.0f + bounce;
        tRadL = 9.0f; tRadR = 9.0f;
        ox = 0; oy = 0;
        break;
      }
      case HICCUP: {
        bool jump = ((millis() - lastHiccupJump) < 220);
        tHL = jump ? 38.0f : 34.0f;
        tHR = jump ? 38.0f : 34.0f;
        tYL = jump ? 12.0f : 18.0f;
        tYR = jump ? 12.0f : 18.0f;
        morphSpeed = 0.45f;
        break;
      }
      case NORMAL:
      default: {
        if (isSleepyNight || petStats.energy < 25.0f) {
          tHL = 20.0f; tHR = 20.0f;
          tYL = 25.0f; tYR = 25.0f;
          tTopLid = (petStats.energy < 20.0f) ? 6.0f : 0.0f;
        } else {
          float wave = sinf(millis() / 700.0f);
          tHL = 34.0f + wave * 1.0f;
          tHR = 34.0f + wave * 1.0f;
          tYL = 18.0f + wave * 1.5f;
          tYR = 18.0f + wave * 1.5f;
        }
        break;
      }
    }

    if (mood == NORMAL || mood == BORED || mood == FOCUSED || mood == HICCUP) {
      int absOx = abs(ox);
      float shrinkW = (float)map(constrain(absOx, 0, 14), 0, 14, 0, 6);
      float shrinkH = (float)map(constrain(absOx, 0, 14), 0, 14, 0, 4);
      float grow    = (float)map(constrain(absOx, 0, 14), 0, 14, 0, 2);
      if (ox > 0) {
        tWR -= shrinkW; tHR -= shrinkH;
        tWL += grow;    tHL += grow;
      } else if (ox < 0) {
        tWL -= shrinkW; tHL -= shrinkH;
        tWR += grow;    tHR += grow;
      }
    }
  }

  if (blinkState == 2) {
    tYL += tHL * 0.5f; tYR += tHR * 0.5f;
    tHL = 3.0f; tHR = 3.0f;
    morphSpeed = 0.65f;
  } else if (blinkState == 1 || blinkState == 3) {
    tYL += tHL * 0.25f; tYR += tHR * 0.25f;
    tHL *= 0.5f; tHR *= 0.5f;
    morphSpeed = 0.55f;
  }

  eyeMorph.wL         += (tWL     - eyeMorph.wL)         * morphSpeed;
  eyeMorph.wR         += (tWR     - eyeMorph.wR)         * morphSpeed;
  eyeMorph.hL         += (tHL     - eyeMorph.hL)         * morphSpeed;
  eyeMorph.hR         += (tHR     - eyeMorph.hR)         * morphSpeed;
  eyeMorph.yL         += (tYL     - eyeMorph.yL)         * morphSpeed;
  eyeMorph.yR         += (tYR     - eyeMorph.yR)         * morphSpeed;
  eyeMorph.radL       += (tRadL   - eyeMorph.radL)       * morphSpeed;
  eyeMorph.radR       += (tRadR   - eyeMorph.radR)       * morphSpeed;
  eyeMorph.topLid     += (tTopLid - eyeMorph.topLid)     * morphSpeed;
  eyeMorph.angrySlant += (tAngry  - eyeMorph.angrySlant) * morphSpeed;
  eyeMorph.sadSlant   += (tSad    - eyeMorph.sadSlant)   * morphSpeed;

  int wL = max(4, (int)roundf(eyeMorph.wL));
  int wR = max(4, (int)roundf(eyeMorph.wR));
  int hL = max(3, (int)roundf(eyeMorph.hL));
  int hR = max(3, (int)roundf(eyeMorph.hR));

  int xL = 24 + ox + jitterX + (32 - wL) / 2;
  int xR = 72 + ox + jitterX + (32 - wR) / 2;
  int yL = (int)roundf(eyeMorph.yL) + oy + jitterY;
  int yR = (int)roundf(eyeMorph.yR) + oy + jitterY;

  int rL = constrain((int)roundf(eyeMorph.radL), 1, min(wL, hL) / 2);
  int rR = constrain((int)roundf(eyeMorph.radR), 1, min(wR, hR) / 2);

  display.fillRoundRect(xL, yL, wL, hL, rL, SSD1306_WHITE);
  display.fillRoundRect(xR, yR, wR, hR, rR, SSD1306_WHITE);

  int lid = (int)roundf(eyeMorph.topLid);
  if (lid >= 1) {
    display.fillRect(xL - 2, yL - 4, wL + 4, lid, SSD1306_BLACK);
    display.fillRect(xR - 2, yR - 4, wR + 4, lid, SSD1306_BLACK);
  }

  int ang = (int)roundf(eyeMorph.angrySlant);
  if (ang >= 2) {
    display.fillTriangle(xL - 2, yL - 4, xL + wL + 2, yL - 4, xL + wL + 2, yL - 4 + ang, SSD1306_BLACK);
    display.fillTriangle(xR - 2, yR - 4, xR + wR + 2, yR - 4, xR - 2, yR - 4 + ang, SSD1306_BLACK);
  }

  int sad = (int)roundf(eyeMorph.sadSlant);
  if (sad >= 2) {
    display.fillTriangle(xL - 2, yL - 4, xL + wL + 2, yL - 4, xL - 2, yL - 4 + sad, SSD1306_BLACK);
    display.fillTriangle(xR - 2, yR - 4, xR + wR + 2, yR - 4, xR + wR + 2, yR - 4 + sad, SSD1306_BLACK);
  }

  if (!isNotifCompact) {
    if (mood == SLEEPING && hL <= 7) {
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      int zOffset = (millis() / 450) % 6;
      display.setCursor(98, 24 - zOffset);
      display.print("Zzz");
    } else if (mood == EXCITED && hL >= 30) {
      display.fillCircle(xL + 11, yL + 9, 4, SSD1306_BLACK);
      display.fillCircle(xL + 23, yL + 20, 2, SSD1306_BLACK);
      display.fillCircle(xR + 11, yR + 9, 4, SSD1306_BLACK);
      display.fillCircle(xR + 23, yR + 20, 2, SSD1306_BLACK);
    } else if (mood == SAD && sad >= 8) {
      int tearY = 48 + ((millis() / 140) % 12);
      display.fillCircle(30, tearY, 2, SSD1306_WHITE);
    } else if (mood == ANGRY && ang >= 10) {
      int vx = 116, vy = 18;
      int p  = (millis() / 220) % 2;
      display.drawLine(vx - 4 - p, vy - 2, vx - 2, vy - 2, SSD1306_WHITE);
      display.drawLine(vx - 2, vy - 2, vx - 2, vy - 4 - p, SSD1306_WHITE);
      display.drawLine(vx + 2, vy - 4 - p, vx + 2, vy - 2, SSD1306_WHITE);
      display.drawLine(vx + 2, vy - 2, vx + 4 + p, vy - 2, SSD1306_WHITE);
      display.drawLine(vx - 4 - p, vy + 2, vx - 2, vy + 2, SSD1306_WHITE);
      display.drawLine(vx - 2, vy + 2, vx - 2, vy + 4 + p, SSD1306_WHITE);
      display.drawLine(vx + 2, vy + 2, vx + 4 + p, vy + 2, SSD1306_WHITE);
      display.drawLine(vx + 2, vy + 2, vx + 2, vy + 4 + p, SSD1306_WHITE);
    } else if (mood == GRUDGE) {
      int dotStep = (millis() / 400) % 4;
      for (int i = 0; i < dotStep; i++) {
        display.fillCircle(104 + i * 6, 16, 1, SSD1306_WHITE);
      }
    }
  }
}

void drawEatingAnimation(unsigned long elapsed) {
  int chew = ((millis() / 150) % 2 == 0) ? -1 : 2;
  display.fillCircle(40, 28 + chew, 12, SSD1306_WHITE);
  display.fillCircle(40, 33 + chew, 12, SSD1306_BLACK);
  display.fillCircle(88, 28 + chew, 12, SSD1306_WHITE);
  display.fillCircle(88, 33 + chew, 12, SSD1306_BLACK);

  int mouthH = ((millis() / 150) % 2 == 0) ? 10 : 4;
  display.fillRoundRect(54, 48 - mouthH / 2, 20, mouthH, 4, SSD1306_WHITE);

  int bites = (int)(elapsed / 700);
  if (bites < 3) {
    int r = 7 - bites * 2;
    display.fillCircle(64, 52, r, SSD1306_WHITE);
    display.fillCircle(64, 52, max(1, r - 4), SSD1306_BLACK);
  } else {
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(49, 54);
    display.print("YUM!");
  }
}

void drawCoffeeAnimation(unsigned long elapsed) {
  int sip = ((millis() / 180) % 2 == 0) ? 0 : 2;
  display.fillCircle(38, 26 + sip, 10, SSD1306_WHITE);
  display.fillCircle(38, 30 + sip, 10, SSD1306_BLACK);
  display.fillCircle(90, 26 + sip, 10, SSD1306_WHITE);
  display.fillCircle(90, 30 + sip, 10, SSD1306_BLACK);

  int st = (millis() / 160) % 2;
  display.drawLine(60 + st, 36, 59 - st, 41, SSD1306_WHITE);
  display.drawLine(67 - st, 35, 68 + st, 41, SSD1306_WHITE);

  display.drawCircle(74, 51, 4, SSD1306_WHITE);
  display.fillCircle(74, 51, 2, SSD1306_BLACK);
  display.fillRoundRect(55, 44, 18, 15, 3, SSD1306_WHITE);
  display.fillRect(58, 46, 12, 3, SSD1306_BLACK);
}

void drawAlarmClockAnimation(const struct SharedData& data) {
  unsigned long t = millis();
  bool tilt = ((t / 65) % 2 == 0);
  int sx = tilt ? -2 : 2;
  int sy = ((t / 130) % 2 == 0) ? -1 : 1;

  int cx = 64 + sx;
  int cy = 34 + sy;

  display.fillCircle(cx - 12, cy - 12, 5, SSD1306_WHITE);
  display.fillCircle(cx + 12, cy - 12, 5, SSD1306_WHITE);

  display.drawLine(cx - 8, cy + 12, cx - 13, cy + 17, SSD1306_WHITE);
  display.drawLine(cx - 9, cy + 12, cx - 14, cy + 17, SSD1306_WHITE);
  display.drawLine(cx + 8, cy + 12, cx + 13, cy + 17, SSD1306_WHITE);
  display.drawLine(cx + 9, cy + 12, cx + 14, cy + 17, SSD1306_WHITE);

  display.fillCircle(cx, cy, 15, SSD1306_WHITE);
  display.fillCircle(cx, cy, 12, SSD1306_BLACK);

  int hx = tilt ? -5 : 5;
  display.drawLine(cx, cy - 15, cx + hx, cy - 21, SSD1306_WHITE);
  display.fillCircle(cx + hx, cy - 21, 2, SSD1306_WHITE);

  display.drawLine(cx, cy - 10, cx, cy - 8, SSD1306_WHITE);
  display.drawLine(cx, cy + 8,  cx, cy + 10, SSD1306_WHITE);
  display.drawLine(cx - 10, cy, cx - 8, cy, SSD1306_WHITE);
  display.drawLine(cx + 8,  cy, cx + 10, cy, SSD1306_WHITE);

  float mAng = (t % 900) * (6.2831f / 900.0f) - 1.5708f;
  display.drawLine(cx, cy, cx + (int)(cosf(mAng) * 8.0f), cy + (int)(sinf(mAng) * 8.0f), SSD1306_WHITE);
  display.drawLine(cx, cy, cx + (tilt ? 5 : 4), cy - 4, SSD1306_WHITE);
  display.fillCircle(cx, cy, 2, SSD1306_WHITE);

  bool waveOut = ((t / 130) % 2 == 0);
  int w1 = waveOut ? 26 : 23;
  int w2 = waveOut ? 32 : 28;
  display.drawLine(cx - w1, cy - 7, cx - w1 - 2, cy, SSD1306_WHITE);
  display.drawLine(cx - w1 - 2, cy, cx - w1, cy + 7, SSD1306_WHITE);
  display.drawLine(cx - w2, cy - 11, cx - w2 - 3, cy, SSD1306_WHITE);
  display.drawLine(cx - w2 - 3, cy, cx - w2, cy + 11, SSD1306_WHITE);

  display.drawLine(cx + w1, cy - 7, cx + w1 + 2, cy, SSD1306_WHITE);
  display.drawLine(cx + w1 + 2, cy, cx + w1, cy + 7, SSD1306_WHITE);
  display.drawLine(cx + w2, cy - 11, cx + w2 + 3, cy, SSD1306_WHITE);
  display.drawLine(cx + w2 + 3, cy, cx + w2, cy + 11, SSD1306_WHITE);

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  if ((t / 800) % 2 == 0) {
    display.setCursor(49, 56);
    display.print(data.timeStr);
  } else {
    display.setCursor(25, 56);
    display.print("SHAKE TO STOP");
  }
}

void drawStudyEyes() {
  unsigned long cycle = millis() % 4000;
  int readX = (cycle < 3400) ? map(cycle, 0, 3400, -7, 7) : map(cycle, 3400, 4000, 7, -7);

  display.drawRoundRect(20 + readX, 15, 38, 28, 8, SSD1306_WHITE);
  display.drawRoundRect(70 + readX, 15, 38, 28, 8, SSD1306_WHITE);
  display.fillRect(58 + readX, 27, 12, 3, SSD1306_WHITE);

  display.fillRoundRect(29 + readX, 24, 20, 14, 4, SSD1306_WHITE);
  display.fillRoundRect(79 + readX, 24, 20, 14, 4, SSD1306_WHITE);

  display.drawLine(46, 58, 64, 55, SSD1306_WHITE);
  display.drawLine(64, 55, 82, 58, SSD1306_WHITE);
  display.drawLine(46, 61, 64, 58, SSD1306_WHITE);
  display.drawLine(64, 58, 82, 61, SSD1306_WHITE);
  display.drawLine(64, 55, 64, 61, SSD1306_WHITE);
}

void drawGuardEyes(bool isWarning) {
  int scanX = (int)roundf(sinf(millis() / 550.0f) * 10.0f);
  int jx = isWarning ? random(-1, 2) : 0;

  display.drawRoundRect(16 + jx, 17, 96, 26, 6, SSD1306_WHITE);
  display.drawRoundRect(17 + jx, 18, 94, 24, 5, SSD1306_WHITE);

  int eyeH = isWarning ? 10 : 14;
  int eyeY = isWarning ? 25 : 23;
  display.fillRoundRect(28 + scanX + jx, eyeY, 24, eyeH, 3, SSD1306_WHITE);
  display.fillRoundRect(76 + scanX + jx, eyeY, 24, eyeH, 3, SSD1306_WHITE);

  if (isWarning) {
    display.fillRect(6, 20, 3, 12, SSD1306_WHITE);
    display.fillRect(6, 35, 3, 3, SSD1306_WHITE);
    display.fillRect(119, 20, 3, 12, SSD1306_WHITE);
    display.fillRect(119, 35, 3, 3, SSD1306_WHITE);
  }

  int laserX = 18 + ((millis() / 16) % 84);
  display.drawLine(16, 53, 112, 53, SSD1306_WHITE);
  display.fillRect(laserX, 51, 10, 5, SSD1306_WHITE);
}

void drawGuardAlertEyes() {
  int jx = random(-2, 3);
  int jy = random(-2, 3);
  bool flash = ((millis() / 140) % 2 == 0);

  display.drawRoundRect(18 + jx, 14 + jy, 92, 26, 5, SSD1306_WHITE);
  display.fillRoundRect(26 + jx, 19 + jy, 28, 16, 3, SSD1306_WHITE);
  display.fillRoundRect(74 + jx, 19 + jy, 28, 16, 3, SSD1306_WHITE);

  display.fillTriangle(24 + jx, 16 + jy, 56 + jx, 16 + jy, 56 + jx, 26 + jy, SSD1306_BLACK);
  display.fillTriangle(72 + jx, 16 + jy, 104 + jx, 16 + jy, 72 + jx, 26 + jy, SSD1306_BLACK);

  if (flash) {
    display.fillRect(6, 16, 4, 14, SSD1306_WHITE);
    display.fillRect(6, 33, 4, 4, SSD1306_WHITE);
    display.fillRect(118, 16, 4, 14, SSD1306_WHITE);
    display.fillRect(118, 33, 4, 4, SSD1306_WHITE);
  }

  if (flash) {
    display.fillRect(12, 46, 104, 15, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
  } else {
    display.drawRect(12, 46, 104, 15, SSD1306_WHITE);
    display.setTextColor(SSD1306_WHITE);
  }
  display.setTextSize(1);
  display.setCursor(22, 50);
  display.print("INTRUDER ALERT!");
}

void drawHappyEyes(int offsetY) {
  display.fillCircle(40, 38 + offsetY, 15, SSD1306_WHITE);
  display.fillCircle(40, 44 + offsetY, 15, SSD1306_BLACK);
  display.fillCircle(88, 38 + offsetY, 15, SSD1306_WHITE);
  display.fillCircle(88, 44 + offsetY, 15, SSD1306_BLACK);
}

void drawGiggleEyes() {
  int bounce = ((millis() / 75) % 2 == 0) ? -2 : 2;
  drawHappyEyes(bounce);
  display.drawLine(14, 30 + bounce, 19, 33 + bounce, SSD1306_WHITE);
  display.drawLine(14, 38 + bounce, 19, 36 + bounce, SSD1306_WHITE);
  display.drawLine(114, 30 + bounce, 109, 33 + bounce, SSD1306_WHITE);
  display.drawLine(114, 38 + bounce, 109, 36 + bounce, SSD1306_WHITE);
}

void drawHeart(int cx, int cy) {
  display.fillCircle(cx - 6, cy - 3, 7, SSD1306_WHITE);
  display.fillCircle(cx + 6, cy - 3, 7, SSD1306_WHITE);
  display.fillTriangle(cx - 13, cy - 1, cx + 13, cy - 1, cx, cy + 13, SSD1306_WHITE);
}

void drawLoveEyes() {
  int pulse = ((millis() / 280) % 2 == 0) ? 0 : -1;
  drawHeart(40, 34 + pulse);
  drawHeart(88, 34 + pulse);
}

void drawSurprisedEyes(int ox, int oy) {
  int sx = ox + random(-1, 2);
  display.fillRoundRect(24 + sx, 16 + oy, 32, 36, 10, SSD1306_WHITE);
  display.fillRoundRect(29 + sx, 21 + oy, 22, 26, 7, SSD1306_BLACK);
  display.fillCircle(40 + sx, 34 + oy, 4, SSD1306_WHITE);

  display.fillRoundRect(72 + sx, 16 + oy, 32, 36, 10, SSD1306_WHITE);
  display.fillRoundRect(77 + sx, 21 + oy, 22, 26, 7, SSD1306_BLACK);
  display.fillCircle(88 + sx, 34 + oy, 4, SSD1306_WHITE);
}

void drawYawnEyes(unsigned long elapsed) {
  display.fillCircle(40, 28, 12, SSD1306_WHITE);
  display.fillCircle(40, 24, 12, SSD1306_BLACK);
  display.fillCircle(88, 28, 12, SSD1306_WHITE);
  display.fillCircle(88, 24, 12, SSD1306_BLACK);

  int mouthH = 4;
  if (elapsed < 1000) mouthH = map(elapsed, 0, 1000, 3, 14);
  else if (elapsed < 1800) mouthH = 14;
  else mouthH = constrain(map(elapsed, 1800, 2500, 14, 3), 3, 14);

  display.fillRoundRect(56, 52 - (mouthH / 2), 16, mouthH, 5, SSD1306_WHITE);
  if (mouthH > 6) {
    display.fillRoundRect(59, 52 - (mouthH / 2) + 2, 10, mouthH - 4, 3, SSD1306_BLACK);
  }
}

void drawSneezeEyes(unsigned long elapsed) {
  if (elapsed < 900) {
    int lift = map(elapsed, 0, 900, 0, 6);
    int h    = map(elapsed, 0, 900, 26, 8);
    display.fillRoundRect(26, 24 - lift, 30, h, 4, SSD1306_WHITE);
    display.fillRoundRect(72, 24 - lift, 30, h, 4, SSD1306_WHITE);
  } else if (elapsed < 1550) {
    int sx = random(-2, 3);
    int sy = random(-2, 3);
    display.drawLine(28 + sx, 24 + sy, 52 + sx, 34 + sy, SSD1306_WHITE);
    display.drawLine(52 + sx, 34 + sy, 28 + sx, 44 + sy, SSD1306_WHITE);
    display.drawLine(28 + sx, 25 + sy, 52 + sx, 35 + sy, SSD1306_WHITE);

    display.drawLine(100 + sx, 24 + sy, 76 + sx, 34 + sy, SSD1306_WHITE);
    display.drawLine(76 + sx, 34 + sy, 100 + sx, 44 + sy, SSD1306_WHITE);
    display.drawLine(100 + sx, 25 + sy, 76 + sx, 35 + sy, SSD1306_WHITE);
  } else {
    drawSurprisedEyes(0, 2);
  }
}

void drawFlyChase(unsigned long elapsed) {
  float t = (float)elapsed / 4600.0f;
  int fx = constrain((int)(t * 124.0f) + 2, 2, 125);
  int fy = 32 + (int)(sinf(t * 12.56f) * 16.0f);

  int ox = constrain(map(fx, 0, 128, -14, 14), -14, 14);
  int oy = constrain(map(fy, 12, 60, -6, 6), -6, 6);

  drawMorphingEyes(NORMAL, ox, oy, 0, false, 0, false);

  display.fillCircle(fx, fy, 2, SSD1306_WHITE);
  if ((millis() / 60) % 2 == 0) {
    display.drawPixel(fx - 2, fy - 2, SSD1306_WHITE);
    display.drawPixel(fx + 2, fy - 2, SSD1306_WHITE);
  } else {
    display.drawPixel(fx - 2, fy + 1, SSD1306_WHITE);
    display.drawPixel(fx + 2, fy + 1, SSD1306_WHITE);
  }
}

void drawCoolEyes(int ox, int oy) {
  display.fillRect(14 + ox, 24 + oy, 100, 4, SSD1306_WHITE);
  display.fillRoundRect(22 + ox, 22 + oy, 36, 22, 5, SSD1306_WHITE);
  display.fillRoundRect(70 + ox, 22 + oy, 36, 22, 5, SSD1306_WHITE);
  display.drawLine(28 + ox, 40 + oy, 40 + ox, 24 + oy, SSD1306_BLACK);
  display.drawLine(30 + ox, 40 + oy, 42 + ox, 24 + oy, SSD1306_BLACK);
  display.drawLine(76 + ox, 40 + oy, 88 + ox, 24 + oy, SSD1306_BLACK);
  display.drawLine(78 + ox, 40 + oy, 90 + ox, 24 + oy, SSD1306_BLACK);
}

void drawWinkEyes(int ox, int oy) {
  display.fillRoundRect(24 + ox, 18 + oy, 32, 34, 7, SSD1306_WHITE);
  display.fillCircle(88 + ox, 38 + oy, 15, SSD1306_WHITE);
  display.fillCircle(88 + ox, 44 + oy, 15, SSD1306_BLACK);
}

void drawDizzyEyes() {
  display.drawLine(26, 20, 54, 48, SSD1306_WHITE);
  display.drawLine(27, 20, 55, 48, SSD1306_WHITE);
  display.drawLine(54, 20, 26, 48, SSD1306_WHITE);
  display.drawLine(55, 20, 27, 48, SSD1306_WHITE);

  display.drawLine(74, 20, 102, 48, SSD1306_WHITE);
  display.drawLine(75, 20, 103, 48, SSD1306_WHITE);
  display.drawLine(102, 20, 74, 48, SSD1306_WHITE);
  display.drawLine(103, 20, 75, 48, SSD1306_WHITE);
}

void drawNotificationBanner(const struct SharedData& data) {
  display.fillRect(0, 34, 128, 30, SSD1306_BLACK);
  display.drawRoundRect(1, 34, 126, 30, 4, SSD1306_WHITE);
  display.fillRect(1, 34, 126, 10, SSD1306_WHITE);

  display.setTextSize(1);
  display.setTextWrap(false);

  char titleLine[21];
  strncpy(titleLine, data.notifTitle, 20);
  titleLine[20] = '\0';
  display.setTextColor(SSD1306_BLACK);
  display.setCursor(4, 35);
  display.print(titleLine);

  display.setTextColor(SSD1306_WHITE);
  char line1[21];
  strncpy(line1, data.notifBody, 20);
  line1[20] = '\0';
  display.setCursor(4, 46);
  display.print(line1);

  if (strlen(data.notifBody) > 20) {
    char line2[21];
    strncpy(line2, data.notifBody + 20, 20);
    line2[20] = '\0';
    display.setCursor(4, 55);
    display.print(line2);
  }
}

void drawSmoothBlinkCurtain(float progress) {
  if (progress <= 0.01f) return;
  int coverH = (int)roundf(progress * 27.0f);
  display.fillRect(0, 10, SCREEN_WIDTH, coverH, SSD1306_BLACK);
  display.fillRect(0, SCREEN_HEIGHT - coverH, SCREEN_WIDTH, coverH, SSD1306_BLACK);
}

// ================= راه‌اندازی =================
void setup() {
  Serial.begin(115200);
  randomSeed(esp_random());

  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(VIBRO_PIN, OUTPUT);
  analogWrite(VIBRO_PIN, 0);

#if BATTERY_ADC_ENABLED
  analogReadResolution(12);
  analogSetPinAttenuation(BATTERY_PIN, ADC_11db);
#endif

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(400000);

  prefs.begin("deskpet", false);
  bondLevel = constrain(prefs.getInt("bond", 50), 0, 100);
  if (prefs.getBytesLength("habits") == sizeof(hourlyVisits)) {
    prefs.getBytes("habits", hourlyVisits, sizeof(hourlyVisits));
  }
  sharedData.alarmEnabled  = prefs.getBool("almEn", false);
  sharedData.alarmHour     = prefs.getInt("almH", 7);
  sharedData.alarmMinute   = prefs.getInt("almM", 30);
  sharedData.powerSaveMode = prefs.getBool("ecoMode", false);

  if (prefs.getBytesLength("petstats") == sizeof(PetStats)) {
    PetStats loaded;
    prefs.getBytes("petstats", &loaded, sizeof(PetStats));
    if (loaded.magic == PET_STATS_MAGIC) {
      petStats = loaded;
      clampPetStats(petStats);
    } else {
      resetPetStatsDefaults();
    }
  } else {
    resetPetStatsDefaults();
  }
  sharedData.stats = petStats;

  if (prefs.isKey("wifiSsid")) {
    String s   = prefs.getString("wifiSsid", "");
    String p   = prefs.getString("wifiPass", "");
    String sip = prefs.getString("staticIp", "");
    String sgw = prefs.getString("staticGw", "");
    strncpy(sharedData.wifiSsid,    s.c_str(),   sizeof(sharedData.wifiSsid) - 1);
    strncpy(sharedData.wifiPass,    p.c_str(),   sizeof(sharedData.wifiPass) - 1);
    strncpy(sharedData.staticIpStr, sip.c_str(), sizeof(sharedData.staticIpStr) - 1);
    strncpy(sharedData.staticGwStr, sgw.c_str(), sizeof(sharedData.staticGwStr) - 1);
  } else {
    strncpy(sharedData.wifiSsid, DEFAULT_WIFI_SSID, sizeof(sharedData.wifiSsid) - 1);
    strncpy(sharedData.wifiPass, DEFAULT_WIFI_PASS, sizeof(sharedData.wifiPass) - 1);
  }

  if (!display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS)) {
    Serial.println("OLED not found!");
    for (;;) delay(1000);
  }

  display.setTextWrap(false);
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(26, 28);
  display.print("Waking up...");
  display.display();

  calibrateTouch();

  if (mpu.begin()) {
    mpuAvailable = true;
    mpu.setAccelerometerRange(MPU6050_RANGE_8_G);
    mpu.setGyroRange(MPU6050_RANGE_500_DEG);
    mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  }

  dataMutex  = xSemaphoreCreateMutex();
  soundQueue = xQueueCreate(10, sizeof(uint8_t));

  lastInteractionTime = millis();
  lastTouchTime       = millis();
  lastMicroBehavior   = millis();
  lastAutoWinkTime    = millis();
  lastNeedsTickTime   = millis();
  lastStatsSaveTime   = millis();

  updateBatteryReading();

  xTaskCreatePinnedToCore(soundTask,   "SoundTask", 4096,  NULL, 2, NULL, 0);
  xTaskCreatePinnedToCore(networkTask, "NetTask",   10240, NULL, 1, NULL, 0);

  playSound(SOUND_BOOT);
}

// ================= حلقه اصلی =================
void loop() {
  if (otaInProgress) {
    analogWrite(VIBRO_PIN, 0);
    noTone(BUZZER_PIN);
    drawOtaScreen(otaProgressPct);
    delay(60);
    return;
  }

  unsigned long now = millis();
  static SharedData localData = sharedData;
  static PetMood lastSyncedMood = NORMAL;

  if (now - lastBatterySampleMs >= 5000) {
    lastBatterySampleMs = now;
    updateBatteryReading();
  }

  bool pomoJustFinished = false;

  if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    if (sharedData.notifActive && (now - sharedData.notifStartTime >= sharedData.notifDuration)) {
      sharedData.notifActive = false;
    }

    if (sharedData.remoteMoodActive && !sharedData.remoteMoodPermanent &&
        (now - sharedData.remoteMoodStart >= sharedData.remoteMoodDuration)) {
      sharedData.remoteMoodActive = false;
    }

    if (sharedData.pomoActive && (now - sharedData.pomoStartTime >= sharedData.pomoTotalMs)) {
      sharedData.pomoActive     = false;
      sharedData.notifActive    = true;
      sharedData.notifType      = 1;
      sharedData.notifStartTime = now;
      sharedData.notifDuration  = 6000;
      strcpy(sharedData.notifTitle, "Focus Done!");
      strcpy(sharedData.notifBody, "Take a short break");
      pomoJustFinished = true;
    }

    sharedData.stats    = petStats;
    sharedData.liveMood = currentMood;
    localData = sharedData;
    xSemaphoreGive(dataMutex);
  }

  if (currentMood != lastSyncedMood) {
    lastSyncedMood  = currentMood;
    wsPushImmediate = true;
  }

  if (localData.lastWebActivity > lastInteractionTime) {
    lastInteractionTime = localData.lastWebActivity;
  }
  if (pomoJustFinished) {
    triggerVibro(185, 350);
    playSound(SOUND_POMO_DONE);
  }

  // پردازش فرمان‌های موتور نیازها و کافئین
  if (pendingFeedAction) {
    pendingFeedAction = false;
    adjustStats(+18.0f, +38.0f, +14.0f, -12.0f, 0.0f, +2.0f, 0.0f);
    petStats.totalFeeds++;
    statsSaveImmediate  = true;
    currentMood         = EATING;
    moodTimer           = now;
    lastInteractionTime = now;
    triggerVibro(160, 120);
    playSound(SOUND_EAT);
  }

  if (pendingCoffeeAction) {
    pendingCoffeeAction = false;
    bool alreadyActive = (caffeineUntilMs > 0 && (long)(caffeineUntilMs - now) > 0);
    caffeineCups = alreadyActive ? min((uint8_t)3, (uint8_t)(caffeineCups + 1)) : 1;

    unsigned long remMs  = alreadyActive ? (caffeineUntilMs - now) : 0;
    unsigned long newDur = min(5400000UL, remMs + 2700000UL); // هر فنجان ۴۵ دقیقه (سقف ۹۰ دقیقه)
    caffeineUntilMs   = now + newDur;
    caffeineTotalMs   = newDur;
    caffeineWasActive = true;

    adjustStats(+35.0f, +6.0f, +8.0f, -6.0f, +2.0f, 0.0f, +1.0f);
    statsSaveImmediate  = true;
    currentMood         = COFFEE;
    moodTimer           = now;
    lastInteractionTime = now;
    triggerVibro(165, 130);
    playSound(SOUND_COFFEE);
    wsPushImmediate     = true;
  }

  if (pendingPlayAction) {
    pendingPlayAction = false;
    adjustStats(-8.0f, -4.0f, +16.0f, -8.0f, +3.5f, +1.0f, +1.5f);
    statsSaveImmediate  = true;
    currentMood         = (random(0, 2) == 0) ? FLY_CHASE : GIGGLE;
    moodTimer           = now;
    lastInteractionTime = now;
    playSound(SOUND_GIGGLE);
  }

  if (pendingStatsReset) {
    pendingStatsReset = false;
    caffeineUntilMs   = 0;
    caffeineTotalMs   = 0;
    caffeineCups      = 0;
    caffeineWasActive = false;
    resetPetStatsDefaults();
    currentMood = HAPPY;
    moodTimer   = now;
    triggerNotification(1, "Personality", "Stats Reset!", 3000);
    playSound(SOUND_BOOT);
  }

  if (now - lastNeedsTickTime >= 1000) {
    lastNeedsTickTime = now;
    if (currentMood == SLEEPING || currentMood == DOZING) {
      adjustStats(+0.14f, -0.003f, +0.002f, -0.04f);
    } else if (currentMood == FLY_CHASE || currentMood == GIGGLE || currentMood == DIZZY) {
      adjustStats(-0.06f, -0.012f, +0.01f, -0.02f);
    } else {
      adjustStats(-0.012f, -0.008f, -0.004f, -0.025f);
    }

    if (petStats.fullness < 20.0f) {
      adjustStats(-0.01f, 0.0f, -0.02f, 0.0f);
    }
  }

  // ذخیره پایدار روی NVS (همه نوشتن‌ها روی هسته ۱)
  if (bondDirty && (now - lastBondSaveTime > 30000)) {
    prefs.putInt("bond", bondLevel);
    bondDirty = false;
    lastBondSaveTime = now;
  }

  if (statsDirty && (statsSaveImmediate || (now - lastStatsSaveTime > 60000))) {
    prefs.putBytes("petstats", &petStats, sizeof(PetStats));
    statsDirty         = false;
    statsSaveImmediate = false;
    lastStatsSaveTime  = now;
  }

  if (alarmPrefsDirty) {
    alarmPrefsDirty = false;
    prefs.putBool("almEn", localData.alarmEnabled);
    prefs.putInt("almH",   localData.alarmHour);
    prefs.putInt("almM",   localData.alarmMinute);
  }

  if (powerSaveDirty) {
    powerSaveDirty = false;
    prefs.putBool("ecoMode", localData.powerSaveMode);
  }

  if (wifiPrefsDirty) {
    wifiPrefsDirty = false;
    prefs.putString("wifiSsid", localData.wifiSsid);
    prefs.putString("wifiPass", localData.wifiPass);
    prefs.putString("staticIp", localData.staticIpStr);
    prefs.putString("staticGw", localData.staticGwStr);
  }

  // خواندن سنسور MPU6050
  float accelX = 0.0f, accelY = 0.0f, accelZ = 9.81f;
  float totalGyro = 0.0f, totalAccel = 9.81f, accelDelta = 0.0f, accelJerk = 0.0f;
  float axisJerk = 0.0f, gyroDelta = 0.0f;
  static float prevAx = 0.0f, prevAy = 0.0f, prevAz = 9.81f;
  static float prevGx = 0.0f, prevGy = 0.0f, prevGz = 0.0f;
  static bool  prevMpuInit = false;

  if (mpuAvailable) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    accelX = a.acceleration.x;
    accelY = a.acceleration.y;
    accelZ = a.acceleration.z;
    totalGyro  = fabsf(g.gyro.x) + fabsf(g.gyro.y) + fabsf(g.gyro.z);
    totalAccel = sqrtf(sq(accelX) + sq(accelY) + sq(accelZ));
    accelDelta = fabsf(totalAccel - 9.81f);
    accelJerk  = fabsf(totalAccel - prevTotalAccel);
    prevTotalAccel = totalAccel;

    if (prevMpuInit) {
      axisJerk  = fabsf(accelX - prevAx) + fabsf(accelY - prevAy) + fabsf(accelZ - prevAz);
      gyroDelta = fabsf(g.gyro.x - prevGx) + fabsf(g.gyro.y - prevGy) + fabsf(g.gyro.z - prevGz);
    }
    prevAx = accelX; prevAy = accelY; prevAz = accelZ;
    prevGx = g.gyro.x; prevGy = g.gyro.y; prevGz = g.gyro.z;
    prevMpuInit = true;
  }

  // پردازش تاچ داخلی ESP32-S3
  bool reading = readInternalTouch();
  if (reading != rawTouchState) {
    rawTouchState   = reading;
    lastTouchBounce = now;
  }

  bool physicalWake = false;

  if ((now - lastTouchBounce) > 40) {
    if (reading && !touchState) {
      touchState          = true;
      touchPressStart     = now;
      holdStage           = 0;
      shakeEnergy         = 0.0f;
      angryAfterDizzy     = false;
      lastInteractionTime = now;
      lastTouchTime       = now;
      lastMicroBehavior   = now;

      if (localData.timeSynced) recordDailyHabit(localData.currentHour);

      if (!localData.alarmRinging) {
        if (localData.guardMode) {
          guardWarnUntil = now + 1800;
          playSound(SOUND_GUARD_WARN);
        } else if (currentMood == GRUDGE) {
          playSound(SOUND_SAD);
        } else if (currentMood == ANGRY || currentMood == DIZZY || currentMood == HICCUP || currentMood == SAD) {
          currentMood = HAPPY;
          moodTimer = now;
          changeBond(2);
          adjustStats(0.0f, 0.0f, +6.0f, -10.0f, 0.0f, +1.0f, 0.0f);
          triggerVibro(160, 120);
          playSound(SOUND_HAPPY);
          physicalWake = true;
        } else if (currentMood == SLEEPING || currentMood == DOZING || currentMood == BORED || currentMood == YAWN) {
          currentMood = NORMAL;
          moodTimer = now;
          physicalWake = true;
        }
      }
    }
    else if (!reading && touchState) {
      touchState = false;
      unsigned long pressDuration = now - touchPressStart;
      if (!localData.guardMode && !localData.alarmRinging && pressDuration < 550 && holdStage == 0) {
        tapCount++;
        lastTapReleaseTime = now;

        uint8_t spamLimit = (bondLevel < 35) ? 3 : 4;
        if (tapCount >= spamLimit) {
          currentMood = ANGRY;
          moodTimer   = now;
          tapCount    = 0;
          changeBond(-2);
          adjustStats(-2.0f, 0.0f, -10.0f, +18.0f);
          triggerVibro(195, 220);
          playSound(SOUND_ANGRY);
          physicalWake = true;
        }
      }
      holdStage = 0;
    }
  }

  if (touchState && !localData.alarmRinging) {
    unsigned long heldMs = now - touchPressStart;
    lastInteractionTime = now;
    lastTouchTime       = now;

    if (localData.guardMode) {
      if (heldMs >= 1500) {
        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
          sharedData.guardMode = false;
          xSemaphoreGive(dataMutex);
        }
        localData.guardMode = false;
        guardAlarmUntil = 0;
        guardWarnUntil  = 0;
        currentMood     = HAPPY;
        moodTimer       = now;
        triggerNotification(1, "Access Granted", "Security Disarmed", 3000);
        triggerVibro(170, 180);
        playSound(SOUND_BOOT);
      }
    } else if (mpuAvailable && abs(accelY) > 3.2f && accelZ > 3.0f && heldMs > 250) {
      if (currentMood != GIGGLE) {
        currentMood = GIGGLE;
        moodTimer   = now;
        changeBond(2);
        adjustStats(-2.0f, 0.0f, +10.0f, -15.0f, +2.0f, +1.0f, 0.0f);
        playSound(SOUND_GIGGLE);
        lastGiggleSoundTime = now;
        physicalWake = true;
      } else if (now - lastGiggleSoundTime > 1200) {
        playSound(SOUND_GIGGLE);
        lastGiggleSoundTime = now;
      }
    }
    else if (heldMs >= 2400) {
      if (holdStage < 2) {
        holdStage   = 2;
        currentMood = LOVE;
        moodTimer   = now;
        changeBond(3);
        petStats.totalPets++;
        petStats.grudge = 0.0f;
        adjustStats(+3.0f, 0.0f, +15.0f, 0.0f, 0.0f, +2.5f, 0.0f);
        statsSaveImmediate = true;
        playSound(SOUND_LOVE);
        lastPurrTime = now;
        physicalWake = true;
      } else {
        currentMood = LOVE;
        moodTimer   = now;
        if (now - lastPurrTime > 850) {
          playSound(SOUND_PURR);
          lastPurrTime = now;
        }
      }
    } else if (heldMs >= 900 && holdStage < 1 && currentMood != GRUDGE) {
      holdStage   = 1;
      currentMood = HAPPY;
      moodTimer   = now;
      changeBond(2);
      adjustStats(0.0f, 0.0f, +8.0f, -10.0f, 0.0f, +1.0f, 0.0f);
      triggerVibro(160, 120);
      playSound(SOUND_HAPPY);
      physicalWake = true;
    }
  }

  if (!touchState && tapCount > 0 && (now - lastTapReleaseTime > 380)) {
    if (!localData.guardMode && !localData.alarmRinging && currentMood != GRUDGE) {
      if (tapCount == 1) {
        currentMood = LOOK_UP;
        moodTimer   = now;
        changeBond(1);
        adjustStats(0.0f, 0.0f, +3.0f, -2.0f, 0.0f, 0.0f, +1.0f);
        playSound(SOUND_CURIOUS);
        physicalWake = true;
      } else if (tapCount == 2) {
        currentMood = WINK;
        moodTimer   = now;
        changeBond(1);
        adjustStats(-1.0f, 0.0f, +5.0f, -4.0f, +1.5f, 0.0f, 0.0f);
        triggerVibro(155, 80);
        playSound(SOUND_HAPPY);
        physicalWake = true;
      } else {
        currentMood = HAPPY;
        moodTimer   = now;
        changeBond(1);
        adjustStats(0.0f, 0.0f, +5.0f, -3.0f, +1.0f, 0.0f, 0.0f);
        playSound(SOUND_HAPPY);
        physicalWake = true;
      }
    }
    tapCount = 0;
  }

  // واکنش به حرکات MPU6050، تق‌تق بیدارباش و نگهبان میز
  if (mpuAvailable && !touchState && !localData.alarmRinging) {
    if (localData.guardMode) {
      if (now - guardArmedAt > 2000) {
        if (accelJerk > 1.85f || totalGyro > 1.70f || accelDelta > 2.20f) {
          guardAlarmUntil = now + 5000;
          guardWarnUntil  = now + 5000;
          if (now - lastGuardAlertTx > 4000) {
            lastGuardAlertTx = now;
            playSound(SOUND_ALARM);
            sendBleMessage("ALERT: Desk breach!");
          }
        }
        else if (accelJerk > 0.70f || totalGyro > 0.55f || accelDelta > 0.85f) {
          guardWarnUntil = now + 2200;
          triggerVibro(175, 140);
          if (now - lastGuardWarnSnd > 1500) {
            lastGuardWarnSnd = now;
            playSound(SOUND_GUARD_WARN);
            sendBleMessage("WARN: Desk vibration");
          }
        }
      }
    } else {
      bool isResting = (currentMood == SLEEPING || currentMood == DOZING ||
                        currentMood == BORED || currentMood == YAWN);

      if (isResting) {
        if (knockCount > 0 && (now - lastKnockTime > 1200)) knockCount = 0;
        bool isDeskKnock = ((axisJerk > 0.45f || gyroDelta > 0.25f || accelJerk > 0.35f) &&
                            totalGyro < 3.5f && accelJerk < 6.5f);
        if (isDeskKnock && (now - lastKnockTime > 140)) {
          lastKnockTime = now;
          knockCount++;
          if (knockCount == 1) {
            knockStirUntil = now + 750;
          } else if (knockCount >= 2) {
            knockCount          = 0;
            currentMood         = CURIOUS;
            curiousTiltRight    = (random(0, 2) == 0);
            moodTimer           = now;
            lastInteractionTime = now;
            lastMicroBehavior   = now;
            nextMicroInterval   = random(40000, 85000);
            adjustStats(0.0f, 0.0f, +2.0f, 0.0f, 0.0f, 0.0f, +1.5f);
            triggerVibro(165, 110);
            playSound(SOUND_CURIOUS);
            physicalWake = true;
          }
        }
      } else {
        knockCount = 0;
      }

      if (totalGyro > 7.5f || accelDelta > 11.5f) {
        shakeEnergy += 1.5f;
        if (shakeEnergy > 35.0f) shakeEnergy = 35.0f;
        lastInteractionTime = now;
      } else {
        shakeEnergy -= 0.5f;
        if (shakeEnergy < 0.0f) shakeEnergy = 0.0f;
      }

      if (accelZ < -6.5f) {
        if (upsideDownCount < 20) upsideDownCount++;
      } else {
        upsideDownCount = 0;
      }

      bool isAsleepOrDozing = (currentMood == SLEEPING || currentMood == DOZING || currentMood == YAWN);
      bool suddenLiftOrDrop = (totalAccel < 6.8f) || (accelJerk > 6.0f && totalGyro < 6.0f);
      if (!isAsleepOrDozing && suddenLiftOrDrop && shakeEnergy < 6.0f && (now - lastSurpriseTime > 2500)) {
        if (surpriseCount < 10) surpriseCount++;
      } else {
        surpriseCount = 0;
      }

      if (upsideDownCount >= 10) {
        if (currentMood != ANGRY) {
          currentMood = ANGRY;
          moodTimer = now;
          lastInteractionTime = now;
          shakeEnergy = 0.0f;
          angryAfterDizzy = false;
          changeBond(-3);
          adjustStats(-4.0f, 0.0f, -15.0f, +28.0f);
          triggerVibro(200, 240);
          playSound(SOUND_ANGRY);
          physicalWake = true;
        }
      } else if (shakeEnergy >= DIZZY_THRESHOLD) {
        if (currentMood != DIZZY) {
          currentMood = DIZZY;
          moodTimer = now;
          lastInteractionTime = now;
          shakeEnergy = 0.0f;
          angryAfterDizzy = true;
          changeBond(-2);
          adjustStats(-6.0f, -3.0f, -10.0f, +22.0f);
          triggerVibro(180, 280);
          playSound(SOUND_DIZZY);
          physicalWake = true;
        }
      } else if (isAsleepOrDozing) {
        if (totalGyro > 4.5f || accelDelta > 6.5f) {
          currentMood = NORMAL;
          moodTimer = now;
          lastInteractionTime = now;
          lastMicroBehavior = now;
          nextMicroInterval = random(40000, 85000);
          physicalWake = true;
        }
      } else if (surpriseCount >= 2 && currentMood != DIZZY && currentMood != ANGRY) {
        if (currentMood != SURPRISED) {
          currentMood = SURPRISED;
          moodTimer = now;
          lastInteractionTime = now;
          lastSurpriseTime = now;
          surpriseCount = 0;
          adjustStats(-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, +1.0f);
          triggerVibro(165, 110);
          playSound(SOUND_SURPRISED);
          physicalWake = true;
        }
      } else if (currentMood == BORED && (totalGyro > 3.5f || accelDelta > 5.0f)) {
        currentMood = NORMAL;
        moodTimer = now;
        lastInteractionTime = now;
        lastMicroBehavior = now;
        physicalWake = true;
      } else if ((currentMood == NORMAL || currentMood == BORED || currentMood == EXCITED) &&
                 abs(accelY) > 5.2f && accelZ > 3.0f && shakeEnergy < 4.0f) {
        currentMood = CURIOUS;
        curiousTiltRight = (accelY > 0);
        moodTimer = now;
        lastInteractionTime = now;
        adjustStats(0.0f, 0.0f, +2.0f, 0.0f, 0.0f, 0.0f, +1.5f);
        playSound(SOUND_CURIOUS);
      }
    }
  }

  if (physicalWake && localData.remoteMoodActive) {
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
      sharedData.remoteMoodActive    = false;
      sharedData.remoteMoodPermanent = false;
      xSemaphoreGive(dataMutex);
    }
    localData.remoteMoodActive = false;
  }

  // مدیریت حالات کافئین، شب و نور خودکار OLED
  bool caffeineActive = (caffeineUntilMs > 0 && (long)(caffeineUntilMs - now) > 0);
  bool isHyper        = caffeineActive && (caffeineCups >= 2);
  bool isSleepyNight  = localData.timeSynced && (localData.currentHour < WAKE_UP_HOUR) && !caffeineActive;

  if (caffeineWasActive && !caffeineActive) {
    caffeineWasActive = false;
    caffeineUntilMs   = 0;
    caffeineTotalMs   = 0;
    caffeineCups      = 0;
    adjustStats(-18.0f, 0.0f, -4.0f, 0.0f); // کرش کافئین بعد از تمام شدن اثر
    if (currentMood == NORMAL || currentMood == EXCITED) {
      currentMood = YAWN;
      moodTimer   = now;
      playSound(SOUND_YAWN);
    }
    wsPushImmediate = true;
  }

  if (isHyper && !localData.powerSaveMode && !localData.guardMode && !localData.alarmRinging &&
      (now - lastHyperBuzzMs > 12000)) {
    lastHyperBuzzMs = now;
    triggerVibro(145, 55);
  }

  uint8_t targetContrast = 220;
  if (localData.powerSaveMode || (localData.batteryMonActive && localData.batteryPercent <= 15)) {
    targetContrast = 35;
  } else if (currentMood == SLEEPING || isSleepyNight) {
    targetContrast = 15;
  }
  setOledContrast(targetContrast);

  static bool wasNight = false;
  if (localData.timeSynced) {
    if (wasNight && !isSleepyNight && !localData.alarmRinging) {
      if (currentMood == SLEEPING || currentMood == DOZING || currentMood == BORED || currentMood == YAWN) {
        currentMood         = HAPPY;
        moodTimer           = now;
        lastInteractionTime = now;
        lastMicroBehavior   = now;
        triggerNotification(1, "Good Morning!", "Ready for a new day!", 5000);
        triggerVibro(165, 200);
        playSound(SOUND_BOOT);
      }
    }
    wasNight = isSleepyNight;
  }

  static bool wasRemoteMood = false;
  static PetMood lastRemoteApplied = NORMAL;

  if (localData.alarmRinging) {
    currentMood = ALARM_RING;
    lastInteractionTime = now;

    if (now - lastAlarmSoundMs > 1200) {
      lastAlarmSoundMs = now;
      playSound(SOUND_CLOCK_ALARM);
    }

    bool shookToStop   = mpuAvailable && (totalGyro > 5.0f || accelDelta > 6.5f);
    bool touchedToStop = touchState && (now - touchPressStart >= 700);
    bool timedOut      = (now - localData.alarmRingStart > 120000UL);

    if (shookToStop || touchedToStop || timedOut) {
      if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        sharedData.alarmRinging     = false;
        sharedData.remoteMoodActive = false;
        xSemaphoreGive(dataMutex);
      }
      localData.alarmRinging = false;
      shakeEnergy = 0.0f;
      currentMood = HAPPY;
      moodTimer   = now;
      triggerVibro(170, 180);
      playSound(SOUND_HAPPY);
      if (!timedOut) {
        triggerNotification(1, "Good Morning!", "Have a great day!", 3500);
      }
    }
  }
  else if (localData.remoteMoodActive) {
    if (!wasRemoteMood || lastRemoteApplied != localData.remoteMood) {
      currentMood = localData.remoteMood;
      moodTimer   = now;
      angryAfterDizzy   = false;
      sneezeSoundPlayed = false;
      lastHiccupJump    = now;
      lastRemoteApplied = localData.remoteMood;
    }
    wasRemoteMood = true;
  }
  else {
    if (wasRemoteMood) {
      currentMood = NORMAL;
      lastMicroBehavior = now;
      wasRemoteMood = false;
    }

    if (currentMood == ALARM_RING) currentMood = NORMAL;

    if (localData.guardMode) {
      currentMood = (now < guardAlarmUntil) ? GUARD_ALERT : GUARD;
    } else if (currentMood == GUARD || currentMood == GUARD_ALERT) {
      currentMood = NORMAL;
    } else if (localData.studyMode &&
               (currentMood == NORMAL || currentMood == BORED || currentMood == EXCITED || currentMood == FOCUSED)) {
      currentMood = STUDY;
    } else if (!localData.studyMode && currentMood == STUDY) {
      currentMood = NORMAL;
    } else if (localData.pomoActive && (currentMood == NORMAL || currentMood == BORED || currentMood == SAD)) {
      currentMood = FOCUSED;
    } else {
      if (currentMood == DIZZY && (now - moodTimer > 3000)) {
        if (angryAfterDizzy) {
          angryAfterDizzy = false;
          currentMood = ANGRY;
          moodTimer = now;
          triggerVibro(195, 240);
          playSound(SOUND_ANGRY);
        } else {
          currentMood = NORMAL;
        }
      }
      else if (currentMood == EATING && (now - moodTimer > 2800)) currentMood = HAPPY;
      else if (currentMood == COFFEE && (now - moodTimer > 2800)) currentMood = isHyper ? EXCITED : HAPPY;
      else if (currentMood == HAPPY && !touchState && (now - moodTimer > 2200)) currentMood = NORMAL;
      else if (currentMood == LOVE && !touchState && (now - moodTimer > 3200)) currentMood = NORMAL;
      else if (currentMood == GIGGLE && !touchState && (now - moodTimer > 1600)) currentMood = NORMAL;
      else if (currentMood == LOOK_UP && (now - moodTimer > 1500)) currentMood = NORMAL;
      else if (currentMood == SURPRISED && (now - moodTimer > 1600)) currentMood = NORMAL;
      else if (currentMood == WINK && (now - moodTimer > 800)) currentMood = NORMAL;
      else if (currentMood == SNEEZE && (now - moodTimer > 2400)) currentMood = NORMAL;
      else if (currentMood == FLY_CHASE && (now - moodTimer > 4600)) currentMood = NORMAL;
      else if (currentMood == HICCUP && (now - moodTimer > 14000)) currentMood = NORMAL;
      else if (currentMood == ANGRY && accelZ > -3.0f && (now - moodTimer > 2500)) {
        currentMood = (petStats.grudge >= 60.0f) ? GRUDGE : NORMAL;
        moodTimer   = now;
      }
      else if (currentMood == GRUDGE && petStats.grudge < 40.0f) currentMood = NORMAL;
      else if (currentMood == CURIOUS && abs(accelY) < 3.5f && (now - moodTimer > 1400)) currentMood = NORMAL;
      else if (currentMood == FOCUSED && !localData.pomoActive) currentMood = NORMAL;
      else if (currentMood == SAD && (now - moodTimer > 12000)) currentMood = NORMAL;

      if (currentMood == NORMAL && petStats.grudge >= 60.0f) {
        currentMood = GRUDGE;
        moodTimer   = now;
      }

      static int lastExcitedHour = -1;
      bool isHabitHour = localData.timeSynced && !isSleepyNight &&
                         (localData.currentHour >= 0 && localData.currentHour < 24) &&
                         (hourlyVisits[localData.currentHour] >= 3);

      if (isHabitHour && currentMood == NORMAL && localData.currentHour != lastExcitedHour) {
        lastExcitedHour = localData.currentHour;
        currentMood = EXCITED;
        moodTimer   = now;
      } else if (currentMood == EXCITED && !localData.remoteMoodActive && (now - moodTimer > 4000)) {
        currentMood = NORMAL;
      }

      if (!localData.pomoActive && !localData.studyMode && !localData.guardMode &&
          currentMood != GRUDGE && !caffeineActive) {
        bool lowEnergy = (petStats.energy < 25.0f) || localData.powerSaveMode;
        unsigned long boredDelay = (isSleepyNight || lowEnergy) ? 30000 : 150000;
        unsigned long yawnDelay  = (isSleepyNight || lowEnergy) ? 50000 : 195000;

        unsigned long idleMs = now - lastInteractionTime;
        if ((currentMood == NORMAL || currentMood == EXCITED) && idleMs > boredDelay) {
          currentMood = BORED;
          moodTimer = now;
        } else if (currentMood == BORED && idleMs > yawnDelay) {
          currentMood = YAWN;
          moodTimer = now;
          playSound(SOUND_YAWN);
        } else if (currentMood == YAWN && (now - moodTimer > 2500)) {
          currentMood = DOZING;
          moodTimer = now;
        } else if (currentMood == DOZING && (now - moodTimer > 10500)) {
          currentMood = SLEEPING;
          moodTimer = now;
        }
      }

      if (currentMood != NORMAL && currentMood != EXCITED) {
        lastMicroBehavior = now;
      }

      if ((currentMood == NORMAL || currentMood == EXCITED) && !isSleepyNight &&
          !localData.pomoActive && !localData.notifActive &&
          (now - lastMicroBehavior > nextMicroInterval)) {
        lastMicroBehavior = now;
        unsigned long minInt = (petStats.playfulness >= 65.0f) ? 28000 : 42000;
        nextMicroInterval = random(minInt, minInt + 42000);

        if (petStats.fullness < 22.0f) {
          currentMood    = SAD;
          moodTimer      = now;
          lastSadWhimper = now;
          playSound(SOUND_SAD);
        } else {
          int roll = random(0, 100);
          int flyLimit = (petStats.playfulness >= 60.0f) ? 45 : 30;
          if (roll < flyLimit) {
            currentMood = FLY_CHASE;
            moodTimer   = now;
          } else if (roll < flyLimit + 22) {
            currentMood       = SNEEZE;
            moodTimer         = now;
            sneezeSoundPlayed = false;
          } else if (roll < flyLimit + 40) {
            currentMood    = HICCUP;
            moodTimer      = now;
            lastHiccupJump = now;
            playSound(SOUND_HICCUP);
          } else if (now - lastTouchTime > 90000) {
            currentMood    = SAD;
            moodTimer      = now;
            lastSadWhimper = now;
            playSound(SOUND_SAD);
          }
        }
      }
    }
  }

  if (currentMood == SNEEZE && !sneezeSoundPlayed && (now - moodTimer >= 900)) {
    sneezeSoundPlayed = true;
    triggerVibro(195, 170);
    playSound(SOUND_SNEEZE);
  }
  if (currentMood == HICCUP && (now - lastHiccupJump >= 1800)) {
    lastHiccupJump = now;
    triggerVibro(155, 65);
    playSound(SOUND_HICCUP);
  }
  if (currentMood == SAD && (now - lastSadWhimper >= 4500)) {
    lastSadWhimper = now;
    playSound(SOUND_SAD);
  }

  // کنترل پیوسته موتور ویبره
  uint8_t vibroOut = 0;
  if (now < guardAlarmUntil || localData.alarmRinging) {
    vibroOut = ((now / 110) % 2 == 0) ? 185 : 0;
  } else if (touchState && currentMood == LOVE) {
    vibroOut = (uint8_t)(185 + (int)(sinf(now / 55.0f) * 35.0f));
  } else if (touchState && currentMood == GIGGLE) {
    vibroOut = ((now / 70) % 2 == 0) ? 185 : 130;
  } else if (now < vibroPulseEnd) {
    vibroOut = vibroPulsePower;
  }
  if (localData.powerSaveMode && vibroOut > 165) vibroOut = 165;
  analogWrite(VIBRO_PIN, vibroOut);

  // حرکت حساس چشم‌ها با ژیروسکوپ + Saccades طبیعی
  if (now - lastSaccadeTime > nextSaccadeInterval) {
    saccadeX = (float)random(-7, 8);
    saccadeY = (float)random(-3, 4);
    lastSaccadeTime     = now;
    nextSaccadeInterval = isHyper ? random(500, 1200) : random(1400, 3600);
  }

  float targetX = saccadeX;
  float targetY = saccadeY;
  if (mpuAvailable && currentMood != BORED && currentMood != GRUDGE) {
    float tiltX = (float)constrain(map((int)(accelY * 10), -70, 70, -14, 14), -14, 14);
    float tiltY = (float)constrain(map((int)(accelX * 10), -70, 70, -6, 6), -6, 6);
    if (abs(accelY) > 1.8f || abs(accelX) > 1.8f) {
      targetX = tiltX;
      targetY = tiltY;
    } else {
      targetX = constrain(tiltX * 0.4f + saccadeX, -12.0f, 12.0f);
      targetY = constrain(tiltY * 0.4f + saccadeY, -5.0f, 5.0f);
    }
  }

  eyeX += (targetX - eyeX) * 0.20f;
  eyeY += (targetY - eyeY) * 0.20f;

  // پلک زدن و جیک‌جیک
  if (currentMood == NORMAL || currentMood == FOCUSED || currentMood == EXCITED) {
    if (blinkPhase == 0 && (now - lastBlinkTime > nextBlinkInterval)) {
      int winkChance = (bondLevel >= 70 || petStats.affection >= 65.0f) ? 8 : 3;
      bool canAutoWink = ((currentMood == NORMAL || currentMood == EXCITED) && !isSleepyNight &&
                          !localData.notifActive && !pendingDoubleBlink && (now - lastAutoWinkTime > 35000));

      if (canAutoWink && random(0, 100) < winkChance) {
        currentMood       = WINK;
        moodTimer         = now;
        lastBlinkTime     = now;
        lastAutoWinkTime  = now;
        nextBlinkInterval = random(2800, 5500);
      } else {
        if (!pendingDoubleBlink && random(0, 100) < 25) pendingDoubleBlink = true;
        blinkPhase    = 1;
        blinkStepTime = now;
      }
    } else if (blinkPhase > 0 && (now - blinkStepTime > 45)) {
      blinkPhase++;
      blinkStepTime = now;
      if (blinkPhase > 3) {
        blinkPhase    = 0;
        lastBlinkTime = now;
        if (pendingDoubleBlink) {
          pendingDoubleBlink = false;
          nextBlinkInterval  = 140;
        } else {
          nextBlinkInterval  = random(2400, 5200);
        }
      }
    }

    if ((currentMood == NORMAL || currentMood == EXCITED) && !isSleepyNight &&
        !localData.notifActive && (now - lastChirpTime > nextChirpInterval)) {
      playSound(SOUND_CHIRP);
      lastChirpTime = now;
      nextChirpInterval = random(20000, 38000);
    }
  } else {
    blinkPhase         = 0;
    pendingDoubleBlink = false;
  }

  // مدیریت ترنزیشن نرم بین حالات گرافیکی
  if (currentMood != displayedMood) {
    bool bothParametric = isParametricMood(currentMood) && isParametricMood(displayedMood);
    bool instantSnap    = (currentMood == GUARD_ALERT || currentMood == SURPRISED || currentMood == ALARM_RING);

    if (bothParametric || instantSnap) {
      displayedMood = currentMood;
      transPhase    = 0;
      transProgress = 0.0f;
    } else if (transPhase == 0) {
      pendingMood   = currentMood;
      transPhase    = 1;
      transProgress = 0.0f;
    } else if (transPhase == 1) {
      pendingMood = currentMood;
    }
  }

  if (transPhase == 1) {
    transProgress += 0.28f;
    if (transProgress >= 1.0f) {
      transProgress = 1.0f;
      displayedMood = pendingMood;
      transPhase    = 2;
    }
  } else if (transPhase == 2) {
    transProgress -= 0.25f;
    if (transProgress <= 0.0f) {
      transProgress = 0.0f;
      transPhase    = 0;
    }
  }

  // رندر یکپارچه OLED
  display.clearDisplay();
  drawTopBar(localData);

  int drawX = (int)round(eyeX);
  int drawY = (int)round(eyeY);

  if (localData.notifActive && !localData.guardMode && !localData.alarmRinging) {
    drawMorphingEyes(NORMAL, drawX, 0, blinkPhase, false, 0, true);
    drawNotificationBanner(localData);
  } else {
    unsigned long moodElapsed = now - moodTimer;

    if (isParametricMood(displayedMood)) {
      drawMorphingEyes(displayedMood, drawX, drawY, blinkPhase, isSleepyNight, moodElapsed, false);
    } else {
      switch (displayedMood) {
        case DIZZY:       drawDizzyEyes(); break;
        case HAPPY:       drawHappyEyes(0); break;
        case LOVE:        drawLoveEyes(); break;
        case SURPRISED:   drawSurprisedEyes(drawX, drawY); break;
        case COOL:        drawCoolEyes(drawX, drawY); break;
        case WINK:        drawWinkEyes(drawX, drawY); break;
        case GIGGLE:      drawGiggleEyes(); break;
        case STUDY:       drawStudyEyes(); break;
        case GUARD:       drawGuardEyes(now < guardWarnUntil); break;
        case GUARD_ALERT: drawGuardAlertEyes(); break;
        case YAWN:        drawYawnEyes(moodElapsed); break;
        case SNEEZE:      drawSneezeEyes(moodElapsed); break;
        case FLY_CHASE:   drawFlyChase(moodElapsed); break;
        case ALARM_RING:  drawAlarmClockAnimation(localData); break;
        case EATING:      drawEatingAnimation(moodElapsed); break;
        case COFFEE:      drawCoffeeAnimation(moodElapsed); break;
        default:          drawMorphingEyes(NORMAL, drawX, drawY, blinkPhase, isSleepyNight, moodElapsed, false); break;
      }
    }

    if (transPhase > 0) drawSmoothBlinkCurtain(transProgress);

    if (localData.guardMode && touchState) {
      unsigned long heldMs = constrain(now - touchPressStart, 0UL, 1500UL);
      int unlockW = map(heldMs, 0, 1500, 0, 88);
      display.fillRect(18, 48, 92, 11, SSD1306_BLACK);
      display.drawRect(18, 48, 92, 11, SSD1306_WHITE);
      display.fillRect(20, 50, unlockW, 7, SSD1306_WHITE);
    } else if (localData.pomoActive && localData.pomoTotalMs > 0 && !localData.alarmRinging) {
      unsigned long elapsed = now - localData.pomoStartTime;
      unsigned long rem = (elapsed < localData.pomoTotalMs) ? (localData.pomoTotalMs - elapsed) : 0;
      int barWidth = constrain((int)((float)rem / (float)localData.pomoTotalMs * 124.0f), 0, 124);
      display.drawRect(1, 58, 126, 5, SSD1306_WHITE);
      display.fillRect(2, 59, barWidth, 3, SSD1306_WHITE);
    }

    if (!localData.guardMode && !localData.alarmRinging) {
      drawWeatherEffect(localData);
    }
  }

  display.display();
  delay((localData.powerSaveMode && displayedMood == SLEEPING) ? 45 : 20);
}