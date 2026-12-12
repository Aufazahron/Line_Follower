/* Dashboard Line Follower — terhubung ke Mosquitto lewat MQTT over WebSocket.
 *
 * Kontrak topik (PREFIX default "robot"):
 *   robot/status        <- ESP32, JSON sama seperti /data di web bawaan (retained tidak perlu)
 *   robot/online        <- ESP32, "1"/"0" (retained, last will "0")
 *   robot/cmd/mode      -> "start" | "end" | "stop" | "kal"
 *   robot/cmd/drive     -> "kiri,kanan"  (-255..255; ESP32 berhenti kalau 600 ms tanpa pesan)
 *   robot/cmd/fan       -> "toggle"
 *   robot/cmd/horn      -> "1" | "0"
 *   robot/cmd/pid       -> JSON {kp,ki,kd,base,max,amb,dkt,fpw}
 *   Deteksi api tidak dikirim ke robot; hasilnya hanya memicu "start" (lihat pemicu otomatis).
 */
(function () {
  "use strict";
  var $ = function (id) { return document.getElementById(id); };

  // ---------- konfigurasi ----------
  // Default: lewat jembatan nginx di origin yang sama (/mqtt), sehingga https -> wss jalan
  // dan perangkat lain tidak perlu menjangkau port 9001. Dari file:// pakai broker langsung.
  var defUrl = location.protocol.indexOf("http") === 0
    ? (location.protocol === "https:" ? "wss://" : "ws://") + location.host + "/mqtt"
    : "ws://localhost:9001";
  var cfg = Object.assign({
    url: defUrl, prefix: "robot", user: "", pass: ""
  }, JSON.parse(localStorage.getItem("lf.cfg") || "{}"));
  var T = {};
  function setTopics() {
    var p = cfg.prefix.replace(/\/+$/, "");
    T = {
      status: p + "/status", online: p + "/online",
      mode: p + "/cmd/mode", drive: p + "/cmd/drive", fan: p + "/cmd/fan",
      horn: p + "/cmd/horn", pid: p + "/cmd/pid"
    };
  }
  setTopics();

  // ---------- log ----------
  var logEl = $("log");
  function log(s) {
    var t = new Date().toLocaleTimeString("id-ID");
    logEl.textContent += t + "  " + s + "\n";
    if (logEl.textContent.length > 20000) logEl.textContent = logEl.textContent.slice(-12000);
    logEl.scrollTop = logEl.scrollHeight;
  }
  $("logClear").onclick = function () { logEl.textContent = ""; };

  // ---------- MQTT ----------
  var client = null, lastStatus = 0, pidFilled = false, robotMode = -1;
  function setMqtt(state, txt) {
    $("dotMqtt").className = "dot" + (state === 1 ? " on" : state === 2 ? " warn" : "");
    $("txtMqtt").textContent = txt;
  }
  function connect() {
    if (client) { try { client.end(true); } catch (e) {} client = null; }
    if (typeof mqtt === "undefined") {
      setMqtt(0, "mqtt.js gagal dimuat (perlu internet untuk CDN)");
      log("Library mqtt.js tidak termuat."); return;
    }
    setMqtt(2, "menyambung…");
    var opts = { reconnectPeriod: 2000, connectTimeout: 5000, clientId: "dash-" + Math.random().toString(16).slice(2, 8), clean: true };
    if (cfg.user) { opts.username = cfg.user; opts.password = cfg.pass; }
    try { client = mqtt.connect(cfg.url, opts); }
    catch (e) { setMqtt(0, "URL tidak valid"); log("Error: " + e.message); return; }
    client.on("connect", function () {
      setMqtt(1, "MQTT tersambung");
      log("Tersambung ke " + cfg.url);
      client.subscribe([T.status, T.online], { qos: 0 });
    });
    client.on("reconnect", function () { setMqtt(2, "menyambung ulang…"); });
    client.on("close", function () { setMqtt(0, "MQTT putus"); });
    client.on("error", function (e) { log("Error: " + (e && e.message)); });
    client.on("message", onMessage);
  }
  function pub(topic, payload, opt) {
    if (!client || !client.connected) return false;
    client.publish(topic, typeof payload === "string" ? payload : JSON.stringify(payload), opt || { qos: 0 });
    return true;
  }

  function onMessage(topic, buf) {
    var s = buf.toString();
    if (topic === T.online) {
      log("robot/online = " + s);
      if (s === "0") setRobot(false);
      return;
    }
    if (topic === T.status) {
      try { renderStatus(JSON.parse(s)); } catch (e) { log("status bukan JSON: " + s.slice(0, 80)); }
    }
  }

  // ---------- status robot ----------
  var MODES = { 0: ["Manual", "man"], 1: ["Auto", "auto"], 2: ["Kalibrasi", "kal"] };
  var PEM = ["Cari", "Dekati", "Tiup", "Mundur", "Cari garis", "Lanjut", "Cari api"];
  var sensorsEl = $("sensors"), firesEl = $("fires");
  for (var i = 0; i < 8; i++) sensorsEl.insertAdjacentHTML("beforeend", '<div class="sensor"><span>' + (i + 1) + "</span><i></i></div>");
  ["Kiri", "Tengah", "Kanan"].forEach(function (n) {
    firesEl.insertAdjacentHTML("beforeend", '<div class="fire"><small>' + n + '</small><b>0</b><div class="bar"><i></i></div></div>');
  });

  function setRobot(on) {
    $("dotRobot").className = "dot" + (on ? " on" : "");
    $("txtRobot").textContent = on ? "robot online" : "robot offline";
    if (!on) { last = null; pemWant = null; $("pemOn").disabled = true; $("pemHint").textContent = "Menunggu robot tersambung."; }
  }
  setInterval(function () { if (lastStatus && Date.now() - lastStatus > 3000) { setRobot(false); lastStatus = 0; robotMode = -1; } }, 1000);

  function renderStatus(d) {
    lastStatus = Date.now(); setRobot(true); robotMode = d.m;
    var m = MODES[d.m] || ["?", ""];
    var b = $("mode"); b.textContent = m[0]; b.className = "mode " + m[1];
    $("msg").textContent = d.msg || "";
    var th = d.th || 0;
    document.querySelectorAll(".sensor").forEach(function (el, k) {
      var v = (d.n && d.n[k]) || 0, pct = Math.max(0, Math.min(100, v / 10));
      el.firstElementChild.nextElementSibling.style.height = pct + "%";
      el.classList.toggle("hit", v >= th);
    });
    var lp = $("linePos");                      // segitiga penunjuk posisi garis (0..7000 = sensor 1..8)
    lp.classList.toggle("on", !!d.ada);
    if (d.ada) lp.style.left = (Math.max(0, Math.min(7000, d.pos)) / 7000 * 87.5 + 6.25) + "%";
    $("sPos").textContent = d.ada ? d.pos : "hilang";
    $("sErr").textContent = d.e;
    $("sL").textContent = d.l; $("sR").textContent = d.r;
    $("sHz").textContent = d.hz;
    $("sPem").textContent = d.pem ? (PEM[d.ps] || d.ps) + (d.jp ? " · " + d.jp + "x" : "") : "nonaktif";
    document.querySelectorAll(".fire").forEach(function (el, k) {
      var v = (d.f && d.f[k]) || 0;
      el.querySelector("b").textContent = v;
      el.querySelector("i").style.width = Math.min(100, v / 10) + "%";
      el.classList.toggle("hot", v > (d.amb || 1e9));
    });
    last = d; renderPem(d);
    var fb = $("bFan"); fb.textContent = d.fan ? "Fan nyala" : "Fan mati"; fb.classList.toggle("on", !!d.fan);
    if (!pidFilled) {
      pidFilled = true;
      ["kp", "ki", "kd", "base", "max", "amb", "dkt", "fpw"].forEach(function (k) { if (d[k] !== undefined) $(k).value = d[k]; });
    }
  }

  // ---------- pemadam otomatis ----------
  // Sakelar mengikuti status.pem dari robot, jadi yang tampil adalah keadaan robot sebenarnya.
  var last = null, pemWant = null, pemAt = 0;
  function renderPem(d) {
    var box = $("pemOn");
    if (d.pem === undefined) { box.disabled = true; $("pemHint").textContent = "Robot tidak melaporkan status pemadam."; return; }
    box.disabled = false;
    if (pemWant !== null && !!d.pem !== pemWant) {
      if (Date.now() - pemAt < 2000) return;               // beri waktu robot menerapkan
      pemWant = null; log("Robot tidak menerapkan perintah pemadam");
      box.checked = !!d.pem; $("pemHint").textContent = "Gagal: firmware robot tidak menerapkan perintah."; return;
    }
    if (pemWant !== null) { pemWant = null; $("pemHint").textContent = ""; }
    box.checked = !!d.pem;
    if (!/^Gagal/.test($("pemHint").textContent))
      $("pemHint").textContent = d.pem ? "Aktif: di mode auto robot mendekati dan meniup api." : "Nonaktif: robot hanya mengikuti garis.";
  }
  $("pemOn").onchange = function () {
    if (!last) { this.checked = !this.checked; return; }
    // kirim semua parameter yang sedang dipakai robot, supaya tidak ada yang tertimpa kosong
    var o = {};
    ["kp", "ki", "kd", "base", "max", "amb", "dkt", "fpw"].forEach(function (k) { if (last[k] !== undefined) o[k] = last[k]; });
    o.pem = this.checked ? 1 : 0;
    if (!pub(T.pid, o, { qos: 1 })) { this.checked = !this.checked; log("Gagal kirim (pemadam): MQTT belum tersambung"); return; }
    pemWant = this.checked; pemAt = Date.now();
    $("pemHint").textContent = "Mengirim ke robot…";
    log("→ pemadam " + (this.checked ? "aktif" : "nonaktif"));
  };

  // ---------- kontrol ----------
  function cmd(topic, payload, label) { if (!pub(topic, payload)) log("Gagal kirim (" + label + "): MQTT belum tersambung"); else log("→ " + label); }
  $("bStart").onclick = function () { cmd(T.mode, "start", "START"); };
  $("bEnd").onclick = function () { cmd(T.mode, "end", "END"); };
  $("bStop").onclick = function () { cmd(T.mode, "stop", "STOP DARURAT"); };
  $("bKal").onclick = function () { cmd(T.mode, "kal", "KALIBRASI"); };
  $("bFan").onclick = function () { cmd(T.fan, "toggle", "FAN toggle"); };
  var hornBtn = $("bHorn");
  function horn(on) { pub(T.horn, on ? "1" : "0"); hornBtn.classList.toggle("on", on); }
  hornBtn.addEventListener("pointerdown", function (e) { e.preventDefault(); horn(true); });
  ["pointerup", "pointerleave", "pointercancel"].forEach(function (ev) { hornBtn.addEventListener(ev, function () { if (hornBtn.classList.contains("on")) horn(false); }); });
  setInterval(function () { if (hornBtn.classList.contains("on")) pub(T.horn, "1"); }, 250);

  $("pidSend").onclick = function () {
    var o = {};
    ["kp", "ki", "kd", "base", "max", "amb", "dkt", "fpw"].forEach(function (k) { var v = $(k).value; if (v !== "") o[k] = Number(v); });
    cmd(T.pid, o, "parameter " + JSON.stringify(o));
  };

  // manual drive: kirim 10 Hz selama tombol ditahan, plus 0,0 saat lepas
  var spd = $("spd"); spd.oninput = function () { $("spdVal").textContent = spd.value; };
  var dir = "s";
  var held = {};
  function driveVec() {
    var s = Number(spd.value), t = Math.round(s * 0.6);
    switch (dir) {
      case "f": return [s, s]; case "b": return [-s, -s];
      case "l": return [-t, t]; case "r": return [t, -t];
      default: return [0, 0];
    }
  }
  function setDir(d) {
    dir = d;
    document.querySelectorAll(".pad button").forEach(function (b) { b.classList.toggle("held", b.dataset.d === d && d !== "s"); });
    var v = driveVec(); pub(T.drive, v[0] + "," + v[1]);
  }
  document.querySelectorAll(".pad button").forEach(function (b) {
    b.addEventListener("pointerdown", function (e) { e.preventDefault(); setDir(b.dataset.d); });
    ["pointerup", "pointerleave", "pointercancel"].forEach(function (ev) { b.addEventListener(ev, function () { if (b.dataset.d !== "s" && dir === b.dataset.d) setDir("s"); }); });
  });
  var KEYS = { ArrowUp: "f", w: "f", ArrowDown: "b", s: "b", ArrowLeft: "l", a: "l", ArrowRight: "r", d: "r", " ": "s" };
  window.addEventListener("keydown", function (e) {
    if (/INPUT|TEXTAREA/.test(document.activeElement.tagName) && document.activeElement.type !== "range") return;
    var d = KEYS[e.key]; if (!d || held[e.key]) return;
    e.preventDefault(); held[e.key] = 1; setDir(d);
  });
  window.addEventListener("keyup", function (e) { if (KEYS[e.key]) { delete held[e.key]; if (KEYS[e.key] !== "s") setDir("s"); } });
  setInterval(function () { if (dir !== "s") { var v = driveVec(); pub(T.drive, v[0] + "," + v[1]); } }, 100);

  // ---------- pengaturan ----------
  $("btnSettings").onclick = function () { $("settings").classList.toggle("hidden"); };
  $("cfgUrl").value = cfg.url; $("cfgPrefix").value = cfg.prefix; $("cfgUser").value = cfg.user; $("cfgPass").value = cfg.pass;
  $("btnConnect").onclick = function () {
    cfg.url = $("cfgUrl").value.trim() || cfg.url;
    cfg.prefix = $("cfgPrefix").value.trim() || "robot";
    cfg.user = $("cfgUser").value; cfg.pass = $("cfgPass").value;
    localStorage.setItem("lf.cfg", JSON.stringify(cfg));
    setTopics(); pidFilled = false; connect();
  };

  // ---------- kamera & deteksi api ----------
  var video = $("video"), overlay = $("overlay"), octx = overlay.getContext("2d");
  var work = document.createElement("canvas"), wctx = work.getContext("2d", { willReadFrequently: true });
  var W = 160, H = 120; work.width = W; work.height = H;
  var stream = null, running = false, hits = 0, fpsN = 0, fpsT = performance.now();
  var th = JSON.parse(localStorage.getItem("lf.th") || "null") || { hue: 45, sat: 45, val: 85, min: 0.3, conf: 3, mask: false };

  var sl = { hue: "tHue", sat: "tSat", val: "tVal", min: "tMin", conf: "tConf" };
  Object.keys(sl).forEach(function (k) {
    var el = $(sl[k]), out = $("v" + sl[k].slice(1));
    el.value = th[k]; out.textContent = th[k];
    el.oninput = function () { th[k] = Number(el.value); out.textContent = el.value; localStorage.setItem("lf.th", JSON.stringify(th)); };
  });
  $("tMask").checked = th.mask;
  $("tMask").onchange = function () { th.mask = this.checked; localStorage.setItem("lf.th", JSON.stringify(th)); };

  $("camToggle").onclick = function () { running ? stopCam() : startCam(); };
  function startCam() {
    if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) {
      $("camHint").textContent = "Kamera butuh localhost atau HTTPS. Buka lewat https://IP-PC:8443 atau http://localhost:8080"; return;
    }
    navigator.mediaDevices.getUserMedia({ video: { width: 640, height: 480 }, audio: false }).then(function (s) {
      stream = s; video.srcObject = s; return video.play();
    }).then(function () {
      running = true; keepAwake(true); autoReset(); $("camHint").style.display = "none";
      $("camToggle").textContent = "Matikan kamera"; $("camToggle").classList.remove("primary");
      overlay.width = video.videoWidth; overlay.height = video.videoHeight;
      requestAnimationFrame(loop);
    }).catch(function (e) { $("camHint").textContent = "Kamera gagal: " + e.message; log("Kamera gagal: " + e.message); });
  }
  function stopCam() {
    running = false; keepAwake(false); auto.since = 0;
    if (stream) stream.getTracks().forEach(function (t) { t.stop(); });
    stream = null; video.srcObject = null; octx.clearRect(0, 0, overlay.width, overlay.height);
    $("camHint").style.display = ""; $("camHint").textContent = "Kamera mati";
    $("camToggle").textContent = "Nyalakan kamera"; $("camToggle").classList.add("primary");
    ["fSeen", "fDir", "fSize", "fFps"].forEach(function (id) { $(id).textContent = "-"; });
  }

  // RGB -> HSV (h derajat, s & v 0..100)
  function hsv(r, g, b) {
    var mx = Math.max(r, g, b), mn = Math.min(r, g, b), d = mx - mn, h = 0;
    if (d) {
      if (mx === r) h = ((g - b) / d) % 6; else if (mx === g) h = (b - r) / d + 2; else h = (r - g) / d + 4;
      h *= 60; if (h < 0) h += 360;
    }
    return [h, mx ? d / mx * 100 : 0, mx / 255 * 100];
  }

  function detect() {
    wctx.drawImage(video, 0, 0, W, H);
    var img = wctx.getImageData(0, 0, W, H), px = img.data, n = 0, sx = 0, minx = W, maxx = 0, miny = H, maxy = 0;
    for (var y = 0; y < H; y++) for (var x = 0; x < W; x++) {
      var i = (y * W + x) * 4, p = hsv(px[i], px[i + 1], px[i + 2]), hit = false;
      // api: merah-oranye-kuning (hue rendah atau melingkar dekat 360), jenuh, terang
      if ((p[0] <= th.hue || p[0] >= 350) && p[1] >= th.sat && p[2] >= th.val) hit = true;
      if (hit) { n++; sx += x; if (x < minx) minx = x; if (x > maxx) maxx = x; if (y < miny) miny = y; if (y > maxy) maxy = y; }
      if (th.mask) { px[i] = px[i + 1] = px[i + 2] = hit ? 255 : 0; px[i + 3] = hit ? 200 : 0; }
    }
    return { n: n, size: n / (W * H) * 100, cx: n ? sx / n / W : 0.5, box: n ? [minx, miny, maxx, maxy] : null, img: img };
  }

  function loop() {
    if (!running) return;
    var r = detect();
    var present = r.size >= th.min;
    hits = present ? Math.min(hits + 1, 99) : 0;
    var seen = hits >= th.conf;
    var d = seen ? (r.cx < 1 / 3 ? "L" : r.cx > 2 / 3 ? "R" : "C") : "-";

    // gambar overlay
    var ow = overlay.width, oh = overlay.height;
    octx.clearRect(0, 0, ow, oh);
    if (th.mask) { wctx.putImageData(r.img, 0, 0); octx.globalAlpha = .6; octx.drawImage(work, 0, 0, ow, oh); octx.globalAlpha = 1; }
    octx.strokeStyle = "rgba(255,255,255,.25)"; octx.lineWidth = 1;
    [1 / 3, 2 / 3].forEach(function (f) { octx.beginPath(); octx.moveTo(ow * f, 0); octx.lineTo(ow * f, oh); octx.stroke(); });
    if (r.box && present) {
      var sx = ow / W, sy = oh / H;
      octx.strokeStyle = seen ? "#FF5A1F" : "#FFC21F"; octx.lineWidth = 3;
      octx.strokeRect(r.box[0] * sx, r.box[1] * sy, (r.box[2] - r.box[0]) * sx, (r.box[3] - r.box[1]) * sy);
      octx.fillStyle = octx.strokeStyle; octx.font = "bold 18px system-ui";
      octx.fillText(seen ? "API " + d : "…", r.box[0] * sx, Math.max(18, r.box[1] * sy - 6));
    }

    $("fSeen").textContent = seen ? "YA" : "tidak"; $("fDir").textContent = d;
    $("fSize").textContent = r.size.toFixed(1);
    fpsN++; var now = performance.now();
    if (now - fpsT >= 1000) { $("fFps").textContent = fpsN; fpsN = 0; fpsT = now; }

    autoLogic(seen);
    setTimeout(function () { requestAnimationFrame(loop); }, 60);   // ~15 fps cukup
  }

  // ---------- pemicu otomatis: lilin menyala -> START robot ----------
  // idle: menunggu api | sent: START dikirim, menunggu robot masuk AUTO | running: robot jalan,
  // tunggu jeda | failed: robot tidak merespons (tekan Reset)
  var auto = { state: "idle", since: 0, at: 0, tries: 0, lastTry: 0 };
  var aCfg = JSON.parse(localStorage.getItem("lf.auto") || "null") || { hold: 1.5, cool: 30 };
  [["aHold", "hold"], ["aCool", "cool"]].forEach(function (p) {
    var el = $(p[0]);
    el.value = aCfg[p[1]];
    el.oninput = function () {            // kolom kosong / tidak valid diabaikan, nilai lama tetap dipakai
      var v = parseFloat(el.value);
      if (isNaN(v) || v < 0) return;
      aCfg[p[1]] = v; localStorage.setItem("lf.auto", JSON.stringify(aCfg));
    };
    el.onblur = function () { el.value = aCfg[p[1]]; };
  });
  // cls menentukan titik aktif di jalur misi; p (0..1) = kemajuan konfirmasi api
  var STEP = { "": 0, peringatan: 0, siaga: 1, hitung: 2, kirim: 3, jalan: 4, gagal: 3 };
  var stepEls = document.querySelectorAll("#mission .track li");
  function autoUI(cls, txt, p) {
    var st = STEP[cls], m = $("mission");
    m.dataset.step = st; m.dataset.kind = cls || "off";
    $("autoState").textContent = txt;
    stepEls.forEach(function (li) {
      var s = Number(li.dataset.s);
      li.classList.toggle("done", s < st);
      li.classList.toggle("active", s === st);
      li.classList.toggle("fail", cls === "gagal" && s === st);
    });
    $("mBar").style.width = (cls === "hitung" ? Math.min(100, (p || 0) * 100) : st > 2 ? 100 : 0) + "%";
  }
  function autoReset() { auto.state = "idle"; auto.since = 0; auto.tries = 0; refreshAutoUI(); }
  function refreshAutoUI() {
    if (!$("autoArm").checked) autoUI("", "Nonaktif");
    else if (!running) autoUI("", "Siaga, tapi kamera belum menyala");
    else autoUI("siaga", "Siaga: menunggu lilin menyala");
  }
  $("autoArm").onchange = function () { log("Pemicu otomatis: " + (this.checked ? "AKTIF" : "nonaktif")); autoReset(); };
  $("autoReset").onclick = autoReset;
  function sendStart() {
    if (!pub(T.mode, "start", { qos: 1 })) { log("START gagal: MQTT belum tersambung"); return false; }
    auto.tries++; auto.lastTry = Date.now(); log("→ START otomatis (percobaan " + auto.tries + ")"); return true;
  }
  function autoLogic(seen) {
    if (!$("autoArm").checked) {
      if (seen) autoUI("peringatan", "Api terdeteksi, tapi pemicu otomatis belum diaktifkan. Start tidak dikirim");
      else refreshAutoUI();
      return;
    }
    var now = Date.now();
    if (auto.state === "idle") {
      if (!seen) { auto.since = 0; refreshAutoUI(); return; }
      if (!auto.since) auto.since = now;
      var held = (now - auto.since) / 1000;
      if (held < aCfg.hold) { autoUI("hitung", "Api terlihat, konfirmasi " + held.toFixed(1) + " dari " + aCfg.hold + " detik", held / aCfg.hold); return; }
      log("Lilin menyala terkonfirmasi (" + aCfg.hold + " dtk)");
      auto.at = now; auto.tries = 0;
      if (robotMode === 1) { auto.state = "running"; autoUI("jalan", "Robot sudah di mode auto"); return; }
      auto.state = "sent"; sendStart();
    } else if (auto.state === "sent") {
      if (robotMode === 1) { auto.state = "running"; log("Robot masuk mode AUTO"); return; }
      if (now - auto.lastTry > 1000) {
        if (auto.tries >= 5) { auto.state = "failed"; log("Robot tidak masuk AUTO setelah 5 percobaan"); return; }
        sendStart();
      }
      autoUI("kirim", "Start dikirim, menunggu robot masuk mode auto (percobaan " + auto.tries + " dari 5)");
    } else if (auto.state === "running") {
      var sisa = Math.ceil(aCfg.cool - (now - auto.at) / 1000);
      autoUI("jalan", (robotMode === 1 ? "Robot jalan" : "Robot sudah berhenti") + (sisa > 0 ? ", bisa memicu lagi dalam " + sisa + " detik" : ""));
      if (sisa <= 0 && robotMode !== 1) { log("Siaga lagi"); autoReset(); }
    } else if (auto.state === "failed") {
      autoUI("gagal", "Gagal: robot tidak merespons. Cek koneksi robot, lalu tekan Reset");
    }
  }
  setInterval(function () { if (!running && $("autoArm").checked) refreshAutoUI(); }, 1000);

  // layar laptop jangan tidur selama kamera menyala
  var wake = null;
  function keepAwake(on) {
    if (!navigator.wakeLock) return;
    if (on) navigator.wakeLock.request("screen").then(function (w) { wake = w; }).catch(function () {});
    else if (wake) { wake.release().catch(function () {}); wake = null; }
  }
  document.addEventListener("visibilitychange", function () { if (running && document.visibilityState === "visible") keepAwake(true); });

  // hanya kalau sedang menyetir manual (selain itu tidak ada yang perlu dihentikan)
  window.addEventListener("beforeunload", function () { if (dir !== "s") pub(T.drive, "0,0"); });
  // dipakai gamepad.js (stik fisik)
  window.LF = {
    drive: function (l, r) { pub(T.drive, l + "," + r); },
    horn: horn, log: log,
    speed: function () { return Number(spd.value); },
    padBusy: function () { return dir !== "s"; }   // tombol di layar / keyboard diutamakan
  };
  connect();
})();
