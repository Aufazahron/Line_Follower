/* Stik fisik (gamepad USB / Bluetooth) dengan tombol yang bisa di-assign.
 * Memakai Gamepad API browser, lalu mengirim lewat fungsi di window.LF (app.js).
 *
 * Satu "binding" = satu tombol {t:"b", i} atau satu arah analog {t:"a", i, s, rest}.
 */
(function () {
  "use strict";
  var $ = function (id) { return document.getElementById(id); };
  var LF = window.LF;

  var ACTIONS = [
    ["maju", "Maju"], ["mundur", "Mundur"], ["kiri", "Belok kiri"], ["kanan", "Belok kanan"],
    ["start", "Start (auto)"], ["end", "End (manual)"], ["stop", "Stop darurat"],
    ["kal", "Kalibrasi"], ["fan", "Fan nyala/mati"], ["horn", "Klakson (tahan)"]
  ];
  var BUTTON_ID = { start: "bStart", end: "bEnd", stop: "bStop", kal: "bKal", fan: "bFan" };
  // susunan "standard" (Xbox / PlayStation)
  var DEFAULTS = {
    maju: { t: "a", i: 1, s: -1, rest: 0 }, mundur: { t: "a", i: 1, s: 1, rest: 0 },
    kiri: { t: "a", i: 2, s: -1, rest: 0 }, kanan: { t: "a", i: 2, s: 1, rest: 0 },
    start: { t: "b", i: 9 }, end: { t: "b", i: 8 }, stop: { t: "b", i: 1 },
    kal: { t: "b", i: 3 }, fan: { t: "b", i: 2 }, horn: { t: "b", i: 0 }
  };
  var DEAD = 0.12;

  function load() {
    try {
      var s = JSON.parse(localStorage.getItem("lf.pad") || "null");
      if (s) return s;
    } catch (e) {}
    return JSON.parse(JSON.stringify(DEFAULTS));
  }
  var map = load();
  function save() { localStorage.setItem("lf.pad", JSON.stringify(map)); }

  var listening = null;   // { act, buttons, axes } saat menunggu input untuk di-assign
  var prev = null;        // status tombol aksi pada polling sebelumnya (deteksi tekan)
  var driving = false, lastDrive = 0, locked = false, hornOn = false, padId = "";

  // ---------- tampilan ----------
  var list = $("padList");
  ACTIONS.forEach(function (a) {
    list.insertAdjacentHTML("beforeend",
      '<div class="bind" id="bind-' + a[0] + '"><span>' + a[1] + '</span><b></b>' +
      '<button class="btn small" data-set="' + a[0] + '">Ubah</button>' +
      '<button class="btn small" data-del="' + a[0] + '" aria-label="Hapus ' + a[1] + '">✕</button></div>');
  });
  function label(b) {
    if (!b) return "belum diatur";
    return b.t === "b" ? "Tombol " + b.i : "Analog " + b.i + (b.s > 0 ? " +" : " −");
  }
  function render() {
    ACTIONS.forEach(function (a) {
      var row = $("bind-" + a[0]), wait = listening && listening.act === a[0];
      row.classList.toggle("wait", !!wait);
      row.querySelector("b").textContent = wait ? "tekan / gerakkan…" : label(map[a[0]]);
      row.querySelector("[data-set]").textContent = wait ? "Batal" : "Ubah";
    });
  }
  list.addEventListener("click", function (e) {
    var set = e.target.dataset.set, del = e.target.dataset.del;
    if (del) { delete map[del]; listening = null; prev = null; save(); }
    else if (set) {
      if (listening && listening.act === set) listening = null;
      else {
        var p = pad();
        if (!p) { LF.log("Stik belum terdeteksi. Tekan salah satu tombol di stik dulu."); return; }
        listening = { act: set, buttons: p.buttons.map(function (b) { return b.value > 0.5; }), axes: p.axes.slice() };
        release();
      }
    } else return;
    render();
  });
  $("padReset").onclick = function () {
    map = JSON.parse(JSON.stringify(DEFAULTS)); listening = null; prev = null; save(); render();
  };

  // ---------- baca stik ----------
  function pad() {
    var l = navigator.getGamepads ? navigator.getGamepads() : [];
    for (var i = 0; i < l.length; i++) if (l[i] && l[i].connected !== false) return l[i];
    return null;
  }
  // nilai 0..1 dari sebuah binding
  function value(p, b) {
    if (!b) return 0;
    if (b.t === "b") return p.buttons[b.i] ? p.buttons[b.i].value : 0;
    if (p.axes[b.i] === undefined) return 0;
    var range = b.s > 0 ? 1 - b.rest : b.rest + 1;          // pemicu L2/R2 bisa diam di -1
    var v = range > 0 ? (p.axes[b.i] - b.rest) * b.s / range : 0;
    return v < DEAD ? 0 : Math.min(1, (v - DEAD) / (1 - DEAD));
  }
  function capture(p) {
    var found = null;
    p.buttons.forEach(function (b, i) {
      var down = b.value > 0.5;
      if (!down) listening.buttons[i] = false;               // boleh dipakai setelah sempat dilepas
      else if (!found && !listening.buttons[i]) found = { t: "b", i: i };
    });
    if (!found) p.axes.forEach(function (v, i) {
      var from = listening.axes[i], d = v - from;
      if (found || Math.abs(d) < 0.6) return;
      var rest = Math.abs(from) > 0.8 ? Math.sign(from) : 0;
      found = { t: "a", i: i, s: v > rest ? 1 : -1, rest: rest };
    });
    if (!found) return;
    map[listening.act] = found;
    LF.log("Stik: " + listening.act + " = " + label(found));
    listening = null; prev = null; save(); render();
  }

  // hentikan semua yang sedang dikendalikan stik
  function release() {
    if (driving) { LF.drive(0, 0); driving = false; }
    if (hornOn) { LF.horn(false); hornOn = false; }
  }

  function tick() {
    var p = pad();
    if (!p) {
      if (padId) { release(); padId = ""; prev = null; listening = null; render(); }
      $("padState").textContent = "Belum terdeteksi. Colok / pasangkan stik lalu tekan salah satu tombolnya.";
      $("padLive").textContent = "";
      return;
    }
    if (p.id !== padId) { padId = p.id; prev = null; locked = true; LF.log("Stik tersambung: " + p.id); }
    $("padState").textContent = "Tersambung: " + p.id;
    if (listening) { capture(p); return; }

    var gas = value(p, map.maju) - value(p, map.mundur);
    var turn = value(p, map.kanan) - value(p, map.kiri);
    $("padLive").textContent = "gas " + Math.round(gas * 100) + "%  belok " + Math.round(turn * 100) + "%";

    // jangan kirim apa pun kalau tab tidak aktif, supaya robot tidak jalan sendiri
    if (document.hidden || !document.hasFocus()) { release(); prev = null; locked = true; return; }

    var now = {};
    ["start", "end", "stop", "kal", "fan", "horn"].forEach(function (k) { now[k] = value(p, map[k]) > 0.5; });
    if (prev) {
      Object.keys(BUTTON_ID).forEach(function (k) {
        if (now[k] && !prev[k]) {
          if (k === "stop") { release(); locked = true; }
          $(BUTTON_ID[k]).click();
        }
      });
      if (now.horn !== prev.horn) { hornOn = now.horn; LF.horn(hornOn); }
    }
    prev = now;

    var moving = Math.abs(gas) > 0 || Math.abs(turn) > 0;
    if (!moving) locked = false;              // setelah STOP / pindah tab, stik harus netral dulu
    if (!moving || locked || now.stop || LF.padBusy()) {
      if (driving) { LF.drive(0, 0); driving = false; }
      return;
    }
    var t = Date.now();
    if (t - lastDrive < 100) return;
    lastDrive = t;
    var l = gas + turn * 0.7, r = gas - turn * 0.7;
    var m = Math.max(1, Math.abs(l), Math.abs(r)), s = LF.speed();
    LF.drive(Math.round(l / m * s), Math.round(r / m * s));
    driving = true;
  }

  window.addEventListener("blur", function () { release(); locked = true; });
  render();
  setInterval(tick, 50);
})();
