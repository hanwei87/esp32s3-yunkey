#include "web_server.h"
#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <esp_wifi.h>
#include <esp_bt.h>
#include "nvs_store.h"
#include "wuling_cloud.h"
#include "ble_car.h"
#include "ble_proximity.h"
#include "display.h"
#include "config.h"

static WebServer server(80);
static bool s_running = false;

static const char HTML_DASHBOARD[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>宝骏云海数字钥匙 控制台</title>
<style>
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; background: #0b0f19; color: #f1f5f9; margin: 0; padding: 20px; }
  .container { max-width: 480px; margin: 0 auto; }
  .card { background: #151d2f; border: 1px solid #1e293b; border-radius: 16px; padding: 20px; margin-bottom: 20px; box-shadow: 0 4px 20px rgba(0,0,0,0.5); }
  h2 { margin-top: 0; font-size: 18px; color: #38bdf8; display: flex; align-items: center; gap: 8px; }
  .badge { display: inline-block; padding: 3px 8px; border-radius: 6px; font-size: 11px; font-weight: bold; }
  .badge-success { background: #166534; color: #86efac; }
  .badge-warn { background: #854d0e; color: #fde047; }
  label { display: block; margin-top: 12px; font-size: 12px; color: #94a3b8; }
  input[type="text"], input[type="password"] { width: 100%; padding: 12px; margin-top: 6px; box-sizing: border-box; background: #0b0f19; border: 1px solid #334155; border-radius: 8px; color: #fff; font-size: 14px; }
  .btn { width: 100%; margin-top: 14px; padding: 12px; border: none; border-radius: 8px; font-size: 15px; font-weight: bold; cursor: pointer; transition: 0.2s; }
  .btn-primary { background: #0284c7; color: white; }
  .btn-primary:hover { background: #0369a1; }
  .btn-success { background: #059669; color: white; }
  .btn-success:hover { background: #047857; }
  .btn-action { padding: 14px; font-size: 16px; border-radius: 10px; margin-top: 8px; }
  .btn-unlock { background: #16a34a; color: white; }
  .btn-lock { background: #dc2626; color: white; }
  .btn-trunk { background: #d97706; color: white; }
  .btn-danger { background: #475569; color: #cbd5e1; font-size: 12px; padding: 8px; margin-top: 8px; }
  .btn-danger:hover { background: #dc2626; color: white; }
  .btn-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin-top: 8px; }
  .info-row { display: flex; justify-content: space-between; padding: 8px 0; border-bottom: 1px solid #1e293b; font-size: 13px; }
  .info-label { color: #64748b; }
  .info-val { font-weight: 500; font-family: monospace; color: #cbd5e1; }
  .tip { font-size: 12px; color: #64748b; margin-top: 8px; line-height: 1.5; }
  
  .range-box { margin-top: 12px; }
  .range-header { display: flex; justify-content: space-between; font-size: 13px; color: #cbd5e1; }
  .range-val { color: #38bdf8; font-family: monospace; font-weight: bold; }
  input[type="range"] { width: 100%; margin-top: 6px; accent-color: #38bdf8; cursor: pointer; }
  .status-pill { display: inline-flex; align-items: center; gap: 6px; padding: 4px 10px; border-radius: 20px; font-size: 12px; font-weight: bold; }
  .status-green { background: rgba(34, 197, 94, 0.15); color: #4ade80; border: 1px solid #22c55e; }
  .status-yellow { background: rgba(234, 179, 8, 0.15); color: #facc15; border: 1px solid #eab308; }
  .status-gray { background: rgba(148, 163, 184, 0.15); color: #94a3b8; border: 1px solid #475569; }

  #toast { position: fixed; top: 20px; left: 50%; transform: translateX(-50%); background: #1e293b; color: #fff; padding: 10px 20px; border-radius: 8px; border: 1px solid #38bdf8; display: none; z-index: 999; box-shadow: 0 4px 12px rgba(0,0,0,0.5); font-size: 14px; text-align: center; }

  .key-list { margin-top: 10px; display: flex; flex-direction: column; gap: 8px; }
  .key-item { background: #0b0f19; border: 1px solid #1e293b; border-radius: 10px; padding: 12px; display: flex; justify-content: space-between; align-items: center; }
  .key-info { display: flex; flex-direction: column; gap: 2px; }
  .key-name { font-size: 14px; font-weight: bold; color: #f1f5f9; display: flex; align-items: center; gap: 6px; }
  .key-sub { font-size: 11px; font-family: monospace; color: #94a3b8; }
  .btn-sm-del { background: #dc2626; color: white; border: none; border-radius: 6px; padding: 6px 12px; font-size: 12px; cursor: pointer; }
  .btn-sm-del:hover { background: #b91c1c; }
  .btn-sm-bind { background: #0284c7; color: white; border: none; border-radius: 6px; padding: 6px 12px; font-size: 12px; cursor: pointer; font-weight: bold; }
  .btn-sm-bind:hover { background: #0369a1; }
  .scan-box { background: #0b0f19; border: 1px dashed #334155; border-radius: 10px; padding: 12px; margin-top: 12px; display: none; }
  .rssi-pill { font-size: 10px; padding: 2px 6px; border-radius: 4px; font-family: monospace; }
  .rssi-strong { background: #166534; color: #86efac; }
  .rssi-med { background: #854d0e; color: #fde047; }
  .rssi-weak { background: #334155; color: #94a3b8; }
</style>
</head>
<body>
<div id="toast"></div>
<div class="container">
  <div style="text-align: center; margin-bottom: 24px;">
    <h1 style="font-size: 22px; margin: 0; color: #fff;">宝骏云海 BLE 车钥匙</h1>
    <p style="font-size: 13px; color: #64748b; margin: 6px 0 0;">ESP32-S3 智能硬件终端</p>
  </div>

  <!-- 卡片 1: 车辆钥匙绑定状态 -->
  <div class="card">
    <h2>当前绑定的车辆</h2>
    <div class="info-row">
      <span class="info-label">车型名称</span>
      <span class="info-val" id="val-car">--</span>
    </div>
    <div class="info-row">
      <span class="info-label">车辆 VIN</span>
      <span class="info-val" id="val-vin">--</span>
    </div>
    <div class="info-row">
      <span class="info-label">蓝牙 MAC</span>
      <span class="info-val" id="val-mac">--</span>
    </div>
    <div class="info-row">
      <span class="info-label">数字钥匙状态</span>
      <span id="val-status">--</span>
    </div>
  </div>

  <!-- 卡片 2: 无感靠近解锁与离开锁车配置 -->
  <div class="card" style="border-color: #0284c7;">
    <h2>📡 靠近感应解锁与离开锁车</h2>
    <div style="display:flex; justify-content: space-between; align-items: center; margin-bottom: 12px;">
      <span style="font-size: 13px; color: #94a3b8;">无感感应状态</span>
      <span id="prox-status-badge" class="status-pill status-gray">待命探测中</span>
    </div>

    <div class="info-row">
      <span class="info-label">手机蓝牙配对链路</span>
      <span id="prox-phone-link" class="info-val">未连接 (广播: Baojun-Key-Link)</span>
    </div>
    <div class="info-row">
      <span class="info-label">实时信号强度 (RSSI)</span>
      <span id="prox-live-rssi" class="info-val">-- dBm</span>
    </div>

    <div style="margin-top: 14px; padding-top: 10px; border-top: 1px solid #1e293b;">
      <div class="range-box">
        <div class="range-header">
          <span>靠近开锁信号门限 (RSSI)</span>
          <span class="range-val" id="disp-unl-rssi">-65 dBm</span>
        </div>
        <input type="range" id="cfg-unl-rssi" min="-85" max="-50" step="1" value="-65" oninput="updateRangeDisp()">
        <div style="display:flex; justify-content: space-between; font-size: 10px; color: #64748b; margin-top: 2px;">
          <span>较远距离提前开 (-85dBm)</span>
          <span>贴近车门才开 (-50dBm)</span>
        </div>
      </div>

      <div class="range-box" style="margin-top: 14px;">
        <div class="range-header">
          <span>离开锁车判定门限 (RSSI)</span>
          <span class="range-val" id="disp-lck-rssi">-85 dBm</span>
        </div>
        <input type="range" id="cfg-lck-rssi" min="-95" max="-70" step="1" value="-85" oninput="updateRangeDisp()">
        <div style="display:flex; justify-content: space-between; font-size: 10px; color: #64748b; margin-top: 2px;">
          <span>极弱/断连后 (-95dBm)</span>
          <span>较弱信号 (-70dBm)</span>
        </div>
      </div>

      <div class="range-box" style="margin-top: 14px;">
        <div class="range-header">
          <span>离开断开防抖延时</span>
          <span class="range-val" id="disp-lck-del">2 秒</span>
        </div>
        <input type="range" id="cfg-lck-del" min="1" max="30" step="1" value="2" oninput="updateRangeDisp()">
        <div style="display:flex; justify-content: space-between; font-size: 10px; color: #64748b; margin-top: 2px;">
          <span>极速落锁防盗 (1s)</span>
          <span>防误锁从容 (30s)</span>
        </div>
      </div>

      <label style="margin-top: 14px;">通用默认手表广播名关键词</label>
      <input type="text" id="cfg-watch" placeholder="默认: FIT (单独戴手表下楼时识别开锁)" value="FIT">

      <div style="display: flex; align-items: center; gap: 8px; margin-top: 14px;">
        <input type="checkbox" id="cfg-enable" checked style="width:18px; height:18px; accent-color: #0284c7;">
        <label for="cfg-enable" style="margin-top:0; font-size: 13px; color: #cbd5e1; cursor: pointer;">启用全自动感应开锁与防抖落锁</label>
      </div>

      <button class="btn btn-primary" id="btn-save-prox" onclick="saveProximity()">💾 保存无感配置并生效</button>
    </div>
  </div>

  <!-- 卡片 2.5: 信任随身钥匙白名单 (支持多手表/手环) -->
  <div class="card" style="border-color: #8b5cf6;">
    <h2 style="color: #a78bfa;">⌚ 随身钥匙白名单 (支持多手表/手环)</h2>
    <p class="tip">支持绑定多块智能手表或手环（如华为 Watch Fit 4、备用手环、第二块手表等）。<br>
    <b style="color: #cbd5e1;">【开锁】</b>任意已绑定的手表或手机靠近车辆时立即解锁。<br>
    <b style="color: #cbd5e1;">【锁车】</b>当全部随身设备离开车辆且防抖超时后自动落锁。</p>

    <!-- 已绑定的钥匙列表 -->
    <div id="trusted-keys-list" class="key-list">
      <div style="font-size: 13px; color: #64748b; text-align: center; padding: 10px;">正在加载钥匙列表...</div>
    </div>

    <!-- 操作按钮组 -->
    <div style="display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin-top: 14px;">
      <button class="btn btn-primary" id="btn-scan-ble" onclick="scanNearbyBle()" style="margin-top:0; background: #7c3aed;">🔍 扫描附近蓝牙</button>
      <button class="btn" onclick="toggleManualAdd()" style="margin-top:0; background: #334155; color: #cbd5e1;">➕ 手动添加</button>
    </div>

    <!-- 雷达扫描结果面板 -->
    <div id="scan-results-box" class="scan-box">
      <div style="display:flex; justify-content: space-between; align-items: center; margin-bottom: 8px;">
        <span style="font-size: 13px; font-weight: bold; color: #a78bfa;">📡 扫描到的周边蓝牙设备</span>
        <button onclick="closeScanResults()" style="background:none; border:none; color:#94a3b8; cursor:pointer; font-size:12px;">关闭</button>
      </div>
      <div id="scan-items" style="display:flex; flex-direction:column; gap:6px; max-height:240px; overflow-y:auto;">
      </div>
    </div>

    <!-- 手动添加面板 -->
    <div id="manual-add-box" class="scan-box">
      <div style="display:flex; justify-content: space-between; align-items: center; margin-bottom: 6px;">
        <span style="font-size: 13px; font-weight: bold; color: #38bdf8;">➕ 手动添加随身钥匙</span>
        <button onclick="toggleManualAdd()" style="background:none; border:none; color:#94a3b8; cursor:pointer; font-size:12px;">取消</button>
      </div>
      <label>钥匙备注名称 (必填)</label>
      <input type="text" id="manual-name" placeholder="例如: 华为 Watch Fit 4 (主用)">
      <label>蓝牙 MAC 地址 (可选，如填写则严格匹配)</label>
      <input type="text" id="manual-mac" placeholder="例如: AA:BB:CC:DD:EE:FF">
      <label>蓝牙广播名关键词 (可选，防止手表MAC随机变动)</label>
      <input type="text" id="manual-keyword" placeholder="例如: FIT 或 HUAWEI">
      <button class="btn btn-primary" onclick="submitManualAdd()" style="margin-top: 12px;">确认添加至白名单</button>
    </div>
  </div>

  <!-- 卡片 3: 车内现场快捷控车与黑匣子调试 -->
  <div class="card" style="border-color: #38bdf8;">
    <h2>🚗 现场车控与黑匣子调试</h2>
    <p class="tip">车内即使无互联网，手机连入车载热点（或在车旁）亦可一键下发原厂加密车控指令：</p>
    <button class="btn btn-action btn-unlock" onclick="sendAction('unlock')">🚪 立即解锁车门 (UNLOCK)</button>
    <div class="btn-grid">
      <button class="btn btn-action btn-lock" onclick="sendAction('lock')">🔒 立即闭锁车门</button>
      <button class="btn btn-action btn-trunk" onclick="sendAction('trunk')">🚘 开启后备箱</button>
    </div>
    <div class="btn-grid" style="margin-top: 10px;">
      <button class="btn btn-action" style="background:#6366f1; color:white;" onclick="sendAction('find')">📢 寻车鸣笛闪灯</button>
      <button class="btn btn-action" style="background:#059669; color:white;" onclick="copyBlackboxLogs()">📋 复制黑匣子日志</button>
    </div>
    <div style="margin-top: 14px;">
      <div style="display:flex; justify-content:space-between; align-items:center; margin-bottom:6px;">
        <span style="font-size:12px; color:#94a3b8;">ESP32 运行与蓝牙通信黑匣子 (最近120条)</span>
        <button onclick="refreshBlackboxView()" style="background:none; border:none; color:#38bdf8; cursor:pointer; font-size:11px;">🔄 刷新日志</button>
      </div>
      <pre id="blackbox-logs" style="background:#070b13; border:1px solid #1e293b; border-radius:8px; padding:10px; font-size:11px; font-family:monospace; color:#a5f3fc; height:140px; overflow-y:auto; white-space:pre-wrap; word-break:break-all; margin:0;">正在获取黑匣子日志...</pre>
    </div>
  </div>

  <!-- 卡片 4: 云端登录拉取钥匙 -->
  <div class="card">
    <h2>五菱官方云端登录与密钥同步</h2>
    <p class="tip">输入你的“五菱汽车 / 菱菱邦”App 注册手机号与密码，ESP32 将直连五菱车联网开放网关，安全拉取名下宝骏云海的蓝牙 MasterKey 写入本地 Flash：</p>

    <label>五菱账号手机号</label>
    <input type="text" id="cloud-mobile" placeholder="例如: 13800138000">

    <label>登录密码</label>
    <input type="password" id="cloud-pwd" placeholder="五菱 App 登录密码">

    <button class="btn btn-primary" id="btn-sync" onclick="syncFromCloud()">一键登录并同步车辆密钥</button>
  </div>

  <!-- 卡片 5: Wi-Fi 网络设置 (车机/手机热点切换) -->
  <div class="card">
    <h2>📶 Wi-Fi 网络配置 (切换车机热点)</h2>
    <p class="tip">当您需要将 ESP32 放到车内并连接车机自带热点，或切换手机热点时配置：</p>

    <div style="background:#0b0f19; border:1px solid #1e293b; border-radius:8px; padding:10px 12px; margin-bottom:12px; font-size:12px; line-height:1.6;">
      <div>模式: <b id="wifi-cur-mode" style="color:#38bdf8;">检测中...</b></div>
      <div>热点: <b id="wifi-cur-ssid" style="color:#f1f5f9;">-</b></div>
      <div>网址: <b id="wifi-cur-ip" style="color:#4ade80;">-</b></div>
    </div>

    <label>Wi-Fi / 热点名称 (SSID)</label>
    <input type="text" id="cfg-wifi-ssid" placeholder="例如: 车机热点名 或 手机热点名">

    <label>Wi-Fi 密码</label>
    <input type="password" id="cfg-wifi-pwd" placeholder="热点密码 (如无密码请留空)">

    <button class="btn btn-primary" id="btn-save-wifi" onclick="saveWifiConfig()" style="background: #2563eb;">💾 保存并重启连接新 Wi-Fi</button>

    <div style="background:rgba(59,130,246,0.1); border:1px solid #1d4ed8; border-radius:8px; padding:10px; margin-top:12px; font-size:11px; color:#93c5fd; line-height:1.5;">
      💡 <b>进车使用小贴士</b>：<br>
      1. <b>建议在家里提前配置</b>：直接在上方填入车机热点（或手机热点）的名称和密码点击保存，拿到车里开机自动秒连！<br>
      2. <b>车里搜不到家里的 Wi-Fi 时</b>：ESP32 会在 10 秒后自动发射热点 <b>Baojun-Key-Setup</b> (无密码)，手机连接该热点后，浏览器打开 <b>http://192.168.4.1</b> 即可随时配置！<br>
      3. <b>日常无感开车无需 Wi-Fi</b>：钥匙开锁纯靠本地蓝牙，车内即使没网也能正常感应解锁与离车闭锁！
    </div>
  </div>

  <!-- 卡片 6: 硬件高级重置 -->
  <div class="card" style="border-color: #334155; opacity: 0.85;">
    <h2 style="font-size: 15px; color: #94a3b8;">系统与设置重置</h2>
    <div class="btn-grid">
      <button class="btn btn-danger" onclick="resetConfig('wifi')">重置 Wi-Fi 配置</button>
      <button class="btn btn-danger" onclick="resetConfig('all')">清除钥匙重置全部</button>
    </div>
  </div>
</div>

<script>
function showToast(msg) {
  const t = document.getElementById('toast');
  t.innerText = msg;
  t.style.display = 'block';
  setTimeout(() => { t.style.display = 'none'; }, 3500);
}

function updateRangeDisp() {
  document.getElementById('disp-unl-rssi').innerText = document.getElementById('cfg-unl-rssi').value + ' dBm';
  document.getElementById('disp-lck-rssi').innerText = document.getElementById('cfg-lck-rssi').value + ' dBm';
  document.getElementById('disp-lck-del').innerText = document.getElementById('cfg-lck-del').value + ' 秒';
}

function escapeHtml(text) {
  if (!text) return '';
  return String(text).replace(/[&<>"']/g, function(m) {
    return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[m];
  });
}

async function loadStatus() {
  try {
    const res = await fetch('/api/status');
    const data = await res.json();
    document.getElementById('val-car').innerText = data.carName || '未绑定';
    document.getElementById('val-vin').innerText = data.vin || '未绑定';
    document.getElementById('val-mac').innerText = data.carMac || '未绑定';
    
    const sElem = document.getElementById('val-status');
    if (data.hasCar) {
      sElem.innerHTML = '<span class="badge badge-success">已安全写入 Flash</span>';
    } else {
      sElem.innerHTML = '<span class="badge badge-warn">待同步</span>';
    }
  } catch (e) {}
}

let isFormInitialized = false;

async function pollProximityStatus() {
  try {
    const res = await fetch('/api/proximity');
    const data = await res.json();

    // 仅在首次加载时填充输入框，绝不覆盖用户正在拖拽的值！
    if (!isFormInitialized) {
      document.getElementById('cfg-enable').checked = data.enabled;
      document.getElementById('cfg-unl-rssi').value = data.unlockRssi;
      document.getElementById('cfg-lck-rssi').value = data.lockRssi;
      document.getElementById('cfg-lck-del').value = data.lockDelaySec;
      document.getElementById('cfg-watch').value = data.watchName || 'FIT';
      updateRangeDisp();
      isFormInitialized = true;
    }

    const linkElem = document.getElementById('prox-phone-link');
    if (data.phoneConnected) {
      linkElem.innerHTML = '<span style="color:#4ade80; font-weight:bold;">● 手机已连接</span>';
    } else {
      linkElem.innerHTML = '<span style="color:#94a3b8">○ 广播待命中 (Baojun-Key-Link)</span>';
    }

    const rssiElem = document.getElementById('prox-live-rssi');
    if (data.liveRssi && data.liveRssi !== 0) {
      rssiElem.innerText = data.liveRssi + ' dBm';
    } else {
      rssiElem.innerText = '-- dBm';
    }

    const badge = document.getElementById('prox-status-badge');
    if (data.state === 'NEAR (UNLOCKED)') {
      badge.className = 'status-pill status-green';
      badge.innerText = '车身在身边 [已开锁]';
    } else if (data.state === 'LEAVING (COUNTDOWN)') {
      badge.className = 'status-pill status-yellow';
      badge.innerText = '正在离开 (' + data.countdown + 's 后落锁)';
    } else {
      badge.className = 'status-pill status-gray';
      badge.innerText = '设备已离开 [已落锁]';
    }
  } catch (e) {}
}

async function saveProximity() {
  const btn = document.getElementById('btn-save-prox');
  btn.disabled = true;
  btn.innerText = "正在保存配置...";

  const payload = {
    enabled: document.getElementById('cfg-enable').checked,
    unlockRssi: parseInt(document.getElementById('cfg-unl-rssi').value),
    lockRssi: parseInt(document.getElementById('cfg-lck-rssi').value),
    lockDelaySec: parseInt(document.getElementById('cfg-lck-del').value),
    watchName: document.getElementById('cfg-watch').value.trim()
  };

  try {
    const res = await fetch('/api/proximity', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    const result = await res.json();
    alert(result.msg || "🎉 配置已成功保存！");
    updateRangeDisp();
  } catch (e) {
    alert("保存失败: " + e.message);
  } finally {
    btn.disabled = false;
    btn.innerText = "💾 保存无感配置并生效";
  }
}

async function loadTrustedKeys() {
  const container = document.getElementById('trusted-keys-list');
  try {
    const res = await fetch('/api/trusted_devices');
    const list = await res.json();
    if (!list || list.length === 0) {
      container.innerHTML = '<div style="font-size: 12px; color: #64748b; text-align: center; padding: 10px; background: #0b0f19; border-radius: 8px;">暂无额外绑定的手表/手环。<br>靠近感应将默认使用上方感应卡片的通用关键词匹配。</div>';
      return;
    }
    let html = '';
    list.forEach((dev, idx) => {
      let matchInfo = [];
      if (dev.mac) matchInfo.push('MAC: ' + dev.mac);
      if (dev.keyword) matchInfo.push('关键词: ' + dev.keyword);
      const matchStr = matchInfo.join(' | ') || '全匹配';

      html += `
        <div class="key-item">
          <div class="key-info">
            <div class="key-name">⌚ ${escapeHtml(dev.name)}</div>
            <div class="key-sub">${escapeHtml(matchStr)}</div>
          </div>
          <button class="btn-sm-del" onclick="unbindDevice(${idx})">移除</button>
        </div>
      `;
    });
    container.innerHTML = html;
  } catch (e) {
    container.innerHTML = '<div style="color: #ef4444; font-size: 12px; text-align: center;">加载白名单失败</div>';
  }
}

function toggleManualAdd() {
  const box = document.getElementById('manual-add-box');
  box.style.display = (box.style.display === 'block') ? 'none' : 'block';
}

function closeScanResults() {
  document.getElementById('scan-results-box').style.display = 'none';
}

let lastDiscoveredList = [];

async function scanNearbyBle() {
  const btn = document.getElementById('btn-scan-ble');
  const box = document.getElementById('scan-results-box');
  const itemsContainer = document.getElementById('scan-items');

  btn.disabled = true;
  btn.innerText = "⏳ 正在雷达扫描中 (2秒)...";
  box.style.display = 'block';
  itemsContainer.innerHTML = '<div style="font-size: 12px; color: #94a3b8; text-align: center; padding: 12px;">正在捕获周围蓝牙广播信标...<br><span style="color:#64748b; font-size:11px;">💡 建议点亮手表屏幕或在手表设置中打开蓝牙界面</span></div>';

  try {
    const res = await fetch('/api/scan_devices');
    const devices = await res.json();
    lastDiscoveredList = devices || [];

    if (!devices || devices.length === 0) {
      itemsContainer.innerHTML = '<div style="font-size: 12px; color: #64748b; text-align: center; padding: 10px;">未扫描到附近的蓝牙设备。<br><span style="color:#94a3b8;">请点亮手表屏幕或打开手表蓝牙设置界面后重试</span></div>';
      return;
    }
    let html = `
      <div style="background:rgba(2,132,199,0.15); border:1px solid #0284c7; border-radius:8px; padding:10px; margin-bottom:10px; font-size:12px; color:#93c5fd; line-height:1.5;">
        <b>💡 如何快速确认哪台是你的手表？</b><br>
        1. <b>看信号强度</b>：把手表放在 ESP32 旁边，列表中<b>绿色最强 (-3x~-4x dBm)</b> 排第一的就是它！<br>
        2. <b>核对手表 MAC</b>：打开手表【设置】->【系统和更新】->【关于手表】，查看 MAC 地址对照绑定即可 100% 确认。
      </div>
    `;

    devices.forEach((d, idx) => {
      const devName = d.name ? d.name : '未知蓝牙广播设备';
      let badgeClass = 'rssi-weak';
      let distTip = '⚪ 较远';
      if (d.rssi >= -50) { badgeClass = 'rssi-strong'; distTip = '🟢 紧贴身边'; }
      else if (d.rssi >= -65) { badgeClass = 'rssi-strong'; distTip = '🟢 就在车旁'; }
      else if (d.rssi >= -80) { badgeClass = 'rssi-med'; distTip = '🟡 房间较近'; }

      let isHuawei = devName.indexOf('华为') >= 0 || devName.indexOf('HUAWEI') >= 0 || devName.indexOf('FIT') >= 0;
      let nameColor = isHuawei ? '#38bdf8' : '#f1f5f9';

      html += `
        <div class="key-item" style="padding: 10px;">
          <div class="key-info">
            <div style="font-size: 13px; font-weight: bold; color: ${nameColor}; display:flex; align-items:center; gap:6px;">
              ${escapeHtml(devName)}
              <span class="rssi-pill ${badgeClass}">${d.rssi} dBm (${distTip})</span>
            </div>
            <div class="key-sub" style="margin-top:3px; color:#94a3b8;">MAC: <b style="color:#cbd5e1; font-family:monospace;">${d.mac}</b></div>
          </div>
          <button class="btn-sm-bind" onclick="quickBindByIndex(${idx})">绑定为钥匙</button>
        </div>
      `;
    });
    itemsContainer.innerHTML = html;
  } catch (e) {
    itemsContainer.innerHTML = '<div style="color: #ef4444; font-size: 12px; text-align: center;">扫描超时或失败: ' + e.message + '</div>';
  } finally {
    btn.disabled = false;
    btn.innerText = "🔍 扫描附近蓝牙";
  }
}

async function quickBindByIndex(idx) {
  if (idx < 0 || idx >= lastDiscoveredList.length) return;
  const d = lastDiscoveredList[idx];
  const name = d.name || '';
  const mac = d.mac || '';

  let isHuawei = name.indexOf('华为') >= 0 || name.indexOf('HUAWEI') >= 0 || name.indexOf('FIT') >= 0;
  let defaultName = isHuawei ? '华为智能手表' : (name && !name.startsWith('【') ? name : '二号随身钥匙');
  let customName = prompt("请输入此钥匙的备注名称:", defaultName);
  if (customName === null) return;
  if (!customName.trim()) customName = defaultName;

  let defaultKw = isHuawei ? 'FIT' : '';
  let keyword = prompt("设置广播名关键词 (华为手表建议填 FIT；留空则根据 MAC 严格绑定):", defaultKw);
  if (keyword === null) keyword = "";

  const payload = {
    name: customName.trim(),
    mac: mac,
    keyword: keyword.trim()
  };

  try {
    const res = await fetch('/api/bind_device', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    const result = await res.json();
    alert(result.msg || "绑定成功！");
    loadTrustedKeys();
  } catch (e) {
    alert("绑定失败: " + e.message);
  }
}

async function submitManualAdd() {
  const name = document.getElementById('manual-name').value.trim();
  const mac = document.getElementById('manual-mac').value.trim();
  const keyword = document.getElementById('manual-keyword').value.trim();

  if (!name) {
    alert("请填写钥匙备注名称！");
    return;
  }
  if (!mac && !keyword) {
    alert("MAC 地址和广播名关键词至少需要填写一项！");
    return;
  }

  const payload = { name, mac, keyword };
  try {
    const res = await fetch('/api/bind_device', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
    const result = await res.json();
    alert(result.msg || "添加成功！");
    document.getElementById('manual-name').value = '';
    document.getElementById('manual-mac').value = '';
    document.getElementById('manual-keyword').value = '';
    toggleManualAdd();
    loadTrustedKeys();
  } catch (e) {
    alert("添加失败: " + e.message);
  }
}

async function unbindDevice(index) {
  if (!confirm("确定要移除该随身钥匙吗？")) return;
  try {
    const res = await fetch('/api/unbind_device?index=' + index, { method: 'POST' });
    const result = await res.json();
    alert(result.msg || "已移除！");
    loadTrustedKeys();
  } catch (e) {
    alert("操作失败: " + e.message);
  }
}

async function syncFromCloud() {
  const m = document.getElementById('cloud-mobile').value.trim();
  const p = document.getElementById('cloud-pwd').value.trim();
  if (!m || !p) {
    alert("请填写手机号和密码！");
    return;
  }
  const btn = document.getElementById('btn-sync');
  btn.disabled = true;
  btn.innerText = "正在请求五菱云端，请稍候...";

  try {
    const res = await fetch('/api/sync_cloud', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ mobile: m, pwd: p })
    });
    const result = await res.json();
    alert(result.msg);
    loadStatus();
  } catch (err) {
    alert("请求失败: " + err.message);
  } finally {
    btn.disabled = false;
    btn.innerText = "一键登录并同步车辆密钥";
  }
}

async function sendAction(act) {
  try {
    const res = await fetch('/api/action?cmd=' + act, { method: 'POST' });
    const result = await res.json();
    showToast(result.msg);
  } catch (err) {
    alert("操作失败: " + err.message);
  }
}

async function resetConfig(type) {
  if (!confirm("确定要执行重置吗？")) return;
  try {
    const res = await fetch('/api/reset?type=' + type, { method: 'POST' });
    const result = await res.json();
    alert(result.msg);
    location.reload();
  } catch (e) {
    alert("重置失败");
  }
}

async function loadWifiInfo() {
  try {
    const res = await fetch('/api/wifi');
    const data = await res.json();
    document.getElementById('wifi-cur-mode').innerText = data.mode || '-';
    document.getElementById('wifi-cur-ssid').innerText = data.ssid || '(尚未设置)';
    document.getElementById('wifi-cur-ip').innerText = data.ip || '-';
    if (data.ssid && !document.getElementById('cfg-wifi-ssid').value) {
      document.getElementById('cfg-wifi-ssid').value = data.ssid;
    }
  } catch (e) {}
}

async function saveWifiConfig() {
  const ssid = document.getElementById('cfg-wifi-ssid').value.trim();
  const pwd = document.getElementById('cfg-wifi-pwd').value.trim();
  if (!ssid) {
    alert("请填写 Wi-Fi / 热点名称 (SSID)！");
    return;
  }
  const btn = document.getElementById('btn-save-wifi');
  btn.disabled = true;
  btn.innerText = "正在保存并重启...";
  try {
    const res = await fetch('/api/wifi', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ ssid, pwd })
    });
    const result = await res.json();
    alert(result.msg || "保存成功！ESP32 将在 1 秒后重启连接新热点");
  } catch (e) {
    alert("保存失败: " + e.message);
  } finally {
    btn.disabled = false;
    btn.innerText = "💾 保存并重启连接新 Wi-Fi";
  }
}

async function refreshBlackboxView() {
  try {
    const res = await fetch('/api/logs');
    const text = await res.text();
    const box = document.getElementById('blackbox-logs');
    if (box) {
      box.innerText = text.trim() ? text : "(黑匣子暂无日志)";
      box.scrollTop = box.scrollHeight;
    }
  } catch (e) {
    const box = document.getElementById('blackbox-logs');
    if (box) box.innerText = "获取失败: " + e.message;
  }
}

async function copyBlackboxLogs() {
  try {
    const res = await fetch('/api/logs');
    const text = await res.text();
    if (!text.trim()) {
      showToast("黑匣子日志为空");
      return;
    }
    if (navigator.clipboard && navigator.clipboard.writeText) {
      await navigator.clipboard.writeText(text);
      showToast("✅ 黑匣子日志已复制到剪贴板！");
    } else {
      const ta = document.createElement("textarea");
      ta.value = text;
      document.body.appendChild(ta);
      ta.select();
      document.execCommand("copy");
      document.body.removeChild(ta);
      showToast("✅ 黑匣子日志已复制到剪贴板！");
    }
    refreshBlackboxView();
  } catch (e) {
    alert("复制失败，请手动从下方控制台复制: " + e.message);
  }
}

loadStatus();
loadTrustedKeys();
loadWifiInfo();
pollProximityStatus();
refreshBlackboxView();
setInterval(pollProximityStatus, 2000);
setInterval(refreshBlackboxView, 3500);
</script>
</body>
</html>
)rawliteral";

static unsigned long s_lastRequestTime = 0;

static void handleRoot() {
    s_lastRequestTime = millis();
    server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    server.sendHeader("Pragma", "no-cache");
    server.sendHeader("Expires", "0");
    server.send(200, "text/html", HTML_DASHBOARD);
}

static void handleApiStatus() {
    s_lastRequestTime = millis();
    CarCredentials creds;
    bool hasCar = NvsStore::loadCarCredentials(creds);

    int8_t wifiTxPowerRaw = 0;
    esp_wifi_get_max_tx_power(&wifiTxPowerRaw);
    esp_power_level_t bleAdvPower = esp_ble_tx_power_get(ESP_BLE_PWR_TYPE_ADV);
    esp_power_level_t bleDftPower = esp_ble_tx_power_get(ESP_BLE_PWR_TYPE_DEFAULT);

    JsonDocument doc;
    doc["hasCar"] = hasCar;
    doc["carName"] = creds.carName.isEmpty() ? "宝骏云海" : creds.carName;
    doc["vin"] = creds.vin;
    doc["carMac"] = creds.carMac;
    doc["ip"] = (WiFi.getMode() == WIFI_AP) ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
    doc["wifiMode"] = (WiFi.getMode() == WIFI_AP) ? "AP" : "STA";
    doc["wifiTxPowerDbm"] = wifiTxPowerRaw * 0.25f;
    doc["bleAdvPowerLevel"] = (int)bleAdvPower;
    doc["bleDftPowerLevel"] = (int)bleDftPower;

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

static void handleGetProximity() {
    ProximityConfig cfg = BleProximity::getConfig();
    JsonDocument doc;
    doc["enabled"] = cfg.enabled;
    doc["unlockRssi"] = cfg.unlockRssi;
    doc["lockRssi"] = cfg.lockRssi;
    doc["lockDelaySec"] = cfg.lockDelaySec;
    doc["watchName"] = cfg.watchName;
    doc["phoneConnected"] = BleProximity::isPhoneConnected();
    doc["liveRssi"] = BleProximity::getLiveRssi();
    doc["state"] = BleProximity::getStateStr();
    doc["countdown"] = BleProximity::getLockCountdown();

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

static void handleSetProximity() {
    if (!server.hasArg("plain")) {
        server.send(400, "application/json", "{\"ok\":false,\"msg\":\"缺少参数\"}");
        return;
    }
    JsonDocument req;
    deserializeJson(req, server.arg("plain"));
    ProximityConfig cfg = BleProximity::getConfig();
    if (!req["enabled"].isNull()) cfg.enabled = req["enabled"].as<bool>();
    if (!req["unlockRssi"].isNull()) cfg.unlockRssi = req["unlockRssi"].as<int8_t>();
    if (!req["lockRssi"].isNull()) cfg.lockRssi = req["lockRssi"].as<int8_t>();
    if (!req["lockDelaySec"].isNull()) cfg.lockDelaySec = req["lockDelaySec"].as<uint16_t>();
    if (!req["watchName"].isNull()) cfg.watchName = req["watchName"].as<String>();

    BleProximity::setConfig(cfg);
    DisplayManager::log("Prox cfg updated");
    server.send(200, "application/json", "{\"ok\":true,\"msg\":\"🎉 感应开锁与防抖参数已成功固化！\"}");
}

static void handleGetTrustedDevices() {
    auto list = BleProximity::getTrustedDevices();
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (const auto& dev : list) {
        JsonObject obj = arr.add<JsonObject>();
        obj["name"] = dev.name;
        obj["mac"] = dev.mac;
        obj["keyword"] = dev.keyword;
    }
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

static void handleScanDevices() {
    auto list = BleProximity::scanNearby(2);
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (const auto& dev : list) {
        JsonObject obj = arr.add<JsonObject>();
        obj["name"] = dev.name;
        obj["mac"] = dev.mac;
        obj["rssi"] = dev.rssi;
    }
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

static void handleBindDevice() {
    if (!server.hasArg("plain")) {
        server.send(400, "application/json", "{\"ok\":false,\"msg\":\"缺少参数\"}");
        return;
    }
    JsonDocument req;
    deserializeJson(req, server.arg("plain"));

    TrustedDevice dev;
    dev.name    = req["name"].as<String>();
    dev.mac     = req["mac"].as<String>();
    dev.keyword = req["keyword"].as<String>();

    if (dev.name.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"msg\":\"钥匙名称不能为空\"}");
        return;
    }

    bool ok = BleProximity::addTrustedDevice(dev);
    if (ok) {
        DisplayManager::log("添加钥匙: " + dev.name);
        server.send(200, "application/json", "{\"ok\":true,\"msg\":\"🎉 设备已成功加入随身钥匙白名单！\"}");
    } else {
        server.send(500, "application/json", "{\"ok\":false,\"msg\":\"保存失败，请检查 Flash 存储\"}");
    }
}

static void handleUnbindDevice() {
    size_t index = 0;
    if (server.hasArg("index")) {
        index = server.arg("index").toInt();
    } else if (server.hasArg("plain")) {
        JsonDocument req;
        deserializeJson(req, server.arg("plain"));
        index = req["index"].as<size_t>();
    }

    bool ok = BleProximity::removeTrustedDevice(index);
    if (ok) {
        DisplayManager::log("移除钥匙索引 #" + String(index));
        server.send(200, "application/json", "{\"ok\":true,\"msg\":\"已从随身钥匙白名单中移除！\"}");
    } else {
        server.send(400, "application/json", "{\"ok\":false,\"msg\":\"未找到对应的钥匙记录\"}");
    }
}

struct CloudSyncTaskParams {
    String mobile;
    String pwd;
    String outMsg;
    bool ok;
    SemaphoreHandle_t doneSem;
};

static void cloudSyncWorkerTask(void* pvParameters) {
    CloudSyncTaskParams* p = (CloudSyncTaskParams*)pvParameters;
    p->ok = WulingCloud::syncFromCloud(p->mobile, p->pwd, p->outMsg);
    xSemaphoreGive(p->doneSem);
    vTaskDelete(NULL);
}

static void handleSyncCloud() {
    if (!server.hasArg("plain")) {
        server.send(400, "application/json", "{\"ok\":false,\"msg\":\"缺少参数\"}");
        return;
    }

    String body = server.arg("plain");
    JsonDocument req;
    deserializeJson(req, body);

    String mobile = req["mobile"].as<String>();
    String pwd    = req["pwd"].as<String>();

    DisplayManager::log("Sync Cloud: " + mobile);

    CloudSyncTaskParams params;
    params.mobile = mobile;
    params.pwd = pwd;
    params.ok = false;
    params.doneSem = xSemaphoreCreateBinary();

    // 创建 32KB 专属栈的 FreeRTOS 任务，彻底杜绝 loopTask 8KB 栈溢出！
    xTaskCreatePinnedToCore(cloudSyncWorkerTask, "cloud_sync", 32768, &params, 1, NULL, 1);

    // 等待云端响应（最多 30 秒）
    if (xSemaphoreTake(params.doneSem, pdMS_TO_TICKS(30000)) == pdTRUE) {
        if (params.ok) {
            BleCarKey::reloadCredentials();
        }
        JsonDocument resp;
        resp["ok"] = params.ok;
        resp["msg"] = params.outMsg;

        String out;
        serializeJson(resp, out);
        server.send(200, "application/json", out);
    } else {
        server.send(504, "application/json", "{\"ok\":false,\"msg\":\"五菱云端请求超时，请检查网络\"}");
    }

    vSemaphoreDelete(params.doneSem);
}

static void handleApiAction() {
    String cmd = server.arg("cmd");
    String msg = "";

    if (cmd == "unlock") {
        BleCarKey::unlockDoor();
        msg = "已触发【解锁】指令，请观察车门响应！";
    } else if (cmd == "lock") {
        BleCarKey::lockDoor();
        msg = "已触发【闭锁】指令，请观察车门响应！";
    } else if (cmd == "trunk") {
        BleCarKey::openTrunk();
        msg = "已触发【开后备箱】指令！";
    } else if (cmd == "find") {
        BleCarKey::findCar();
        msg = "已触发【寻车鸣笛】指令！";
    } else {
        msg = "未知动作: " + cmd;
    }

    server.send(200, "application/json", "{\"ok\":true,\"msg\":\"" + msg + "\"}");
}

static void handleApiWifi() {
    if (server.method() == HTTP_GET) {
        String ssid, pwd;
        bool has = NvsStore::loadWifi(ssid, pwd);
        JsonDocument doc;
        doc["hasWifi"] = has;
        doc["ssid"] = ssid;
        doc["ip"] = (WiFi.getMode() == WIFI_AP) ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
        doc["mode"] = (WiFi.getMode() == WIFI_AP) ? "配网热点 (AP)" : "局域网 (STA)";
        String out;
        serializeJson(doc, out);
        server.send(200, "application/json", out);
    } else if (server.method() == HTTP_POST) {
        String body = server.arg("plain");
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, body);
        if (err) {
            server.send(400, "application/json", "{\"ok\":false,\"msg\":\"参数格式错误\"}");
            return;
        }
        String ssid = doc["ssid"] | "";
        String pwd  = doc["pwd"]  | "";
        ssid.trim();
        pwd.trim();
        if (ssid.length() == 0) {
            server.send(400, "application/json", "{\"ok\":false,\"msg\":\"Wi-Fi名称不能为空！\"}");
            return;
        }
        NvsStore::saveWifi(ssid, pwd);
        server.send(200, "application/json", "{\"ok\":true,\"msg\":\"Wi-Fi 配置已保存！设备将在 1 秒后重启并连接...\"}");
        delay(1000);
        ESP.restart();
    }
}

static void handleApiLogs() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(200, "text/plain; charset=utf-8", DisplayManager::getBlackboxLogs());
}

static void handleApiReset() {
    String type = server.arg("type");
    if (type == "wifi") {
        NvsStore::clearWifi();
        server.send(200, "application/json", "{\"ok\":true,\"msg\":\"Wi-Fi 配置已清除，设备即将重启进入配网模式\"}");
        delay(800);
        ESP.restart();
    } else if (type == "all") {
        NvsStore::clearWifi();
        NvsStore::clearCarCredentials();
        server.send(200, "application/json", "{\"ok\":true,\"msg\":\"所有配置已重置，设备即将重启\"}");
        delay(800);
        ESP.restart();
    } else {
        server.send(400, "application/json", "{\"ok\":false,\"msg\":\"参数错误\"}");
    }
}

void WebConfigServer::startServer() {
    static bool s_routesRegistered = false;
    if (!s_routesRegistered) {
        server.on("/", HTTP_GET, handleRoot);
        server.on("/api/status", HTTP_GET, handleApiStatus);
        server.on("/api/proximity", HTTP_GET, handleGetProximity);
        server.on("/api/proximity", HTTP_POST, handleSetProximity);
        server.on("/api/trusted_devices", HTTP_GET, handleGetTrustedDevices);
        server.on("/api/scan_devices", HTTP_GET, handleScanDevices);
        server.on("/api/bind_device", HTTP_POST, handleBindDevice);
        server.on("/api/unbind_device", HTTP_POST, handleUnbindDevice);
        server.on("/api/wifi", HTTP_GET, handleApiWifi);
        server.on("/api/wifi", HTTP_POST, handleApiWifi);
        server.on("/api/sync_cloud", HTTP_POST, handleSyncCloud);
        server.on("/api/action", HTTP_POST, handleApiAction);
        server.on("/api/logs", HTTP_GET, handleApiLogs);
        server.on("/api/reset", HTTP_POST, handleApiReset);

        // OTA 固件空中无线升级接口
        server.on("/update", HTTP_POST, []() {
            server.sendHeader("Connection", "close");
            server.send(200, "text/plain", (Update.hasError()) ? "OTA_FAIL" : "OTA_OK");
            delay(500);
            ESP.restart();
        }, []() {
            HTTPUpload& upload = server.upload();
            if (upload.status == UPLOAD_FILE_START) {
                DisplayManager::log("开始OTA无线升级...");
                if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
                    DisplayManager::log("OTA Begin失败");
                }
            } else if (upload.status == UPLOAD_FILE_WRITE) {
                if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
                    DisplayManager::log("OTA 写入失败");
                }
            } else if (upload.status == UPLOAD_FILE_END) {
                if (Update.end(true)) {
                    DisplayManager::log("OTA 成功! 即将重启...");
                } else {
                    DisplayManager::log("OTA 结束校验失败");
                }
            }
        });
        s_routesRegistered = true;
    }

    if (!s_running) {
        server.begin();
        s_running = true;
        s_lastRequestTime = millis();
        DisplayManager::log("Web Server Started");
    }
}

void WebConfigServer::handleClient() {
    if (s_running) {
        server.handleClient();
    }
}

void WebConfigServer::stop() {
    if (s_running) {
        server.stop();
        s_running = false;
    }
}

bool WebConfigServer::isRunning() {
    return s_running;
}

unsigned long WebConfigServer::getLastRequestTime() {
    return s_lastRequestTime;
}
