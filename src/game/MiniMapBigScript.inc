R"JS(
(function () {
  var E = window.engine;
)JS"
R"JS(
  if (!E || !document.head || window.__tkMapDone) return;
  window.__tkMapDone = true;

  var init = window.__tkMapInit;
  function T(id, en) { return (init.tx && init.tx[id]) || en; }
  var cx = init.x, cz = init.z, viewH = init.h;
  var built = null;
  var dragging = null, closing = false, restored = false, sentHover = '';
  var mouseX = -1, mouseY = -1;
  var markers = [], self = null, data = {};
  var points = [], toastTimer = 0;
  var images = {};
)JS"
R"JS(
  function send(s) { try { E.TriggerEvent('tk:mm:' + s); } catch (e) {} }
  function log(s) { send('l:' + encodeURIComponent(String(s))); }
  function el(cls, tag) {
    var d = document.createElement(tag || 'div');
    if (cls) d.className = cls;
    return d;
  }

  var style = document.createElement('style');
  style.textContent = [
    '#root{display:none;}',
    '#tk-map{position:absolute;left:0;top:0;width:100vw;height:100vh;z-index:99999;overflow:hidden;background-color:#15151a;font-family:"Minecraft Seven v2",var(--localeSpecificNotoSansFonts);}',
    '#tk-map-img{position:absolute;}',
    '.tk-map-m{position:absolute;width:3vh;height:3vh;margin-left:-1.5vh;margin-top:-1.5vh;}',
    '.tk-map-m.mob{width:2.4vh;height:2.4vh;margin-left:-1.2vh;margin-top:-1.2vh;}',
    '#tk-map-bar{position:absolute;left:0;top:0;width:100%;display:flex;flex-direction:row;align-items:center;padding:0.7vh 1vw;background-color:rgba(0,0,0,0.65);color:#ffffff;font-size:1.9vh;}',
    '#tk-map-self{flex-grow:0;flex-shrink:0;margin-right:2vw;}',
    '#tk-map-hover{flex-grow:1;flex-shrink:1;min-width:0;color:#c8c8d0;}',
    '#tk-map-center{flex-shrink:0;padding:0.3vh 0.8vw;background-color:rgba(255,255,255,0.18);}',
    '#tk-map-y{flex-shrink:0;display:flex;flex-direction:row;align-items:center;margin-right:1.2vw;}',
    '.tk-map-b{padding:0.3vh 0.7vw;margin-left:0.3vw;background-color:rgba(255,255,255,0.18);}',
    '.tk-map-b.on{background-color:rgba(120,200,255,0.45);}',
    '#tk-map-hint{flex-shrink:0;margin-right:1.2vw;color:#9a9aa6;font-size:1.6vh;}',
    '.tk-map-w{position:absolute;width:0;height:0;}',
    '.tk-map-wd{position:absolute;left:-1vh;top:-1vh;width:2vh;height:2vh;transform:rotate(45deg);border-style:solid;border-width:0.4vh;}',
    '.tk-map-wl{position:absolute;top:1.5vh;white-space:nowrap;padding:0.1vh 0.4vw;font-size:1.5vh;color:#ffffff;background-color:rgba(0,0,0,0.55);}',
    '#tk-map-toast{position:absolute;left:0;bottom:4vh;width:100%;display:flex;flex-direction:row;justify-content:center;}',
    '#tk-map-toast>div{padding:0.6vh 1.2vw;font-size:1.8vh;color:#ffffff;background-color:rgba(0,0,0,0.7);}'
  ].join('');
  document.head.appendChild(style);

  var gui = el(); gui.id = 'tk-map';
  var img = el('', 'img'); img.id = 'tk-map-img';
  var layer = el();
  var bar = el(); bar.id = 'tk-map-bar';
  var selfText = el(); selfText.id = 'tk-map-self';
  var hoverText = el(); hoverText.id = 'tk-map-hover';
  var center = el(); center.id = 'tk-map-center'; center.textContent = T('center', 'Center');
  var hint = el(); hint.id = 'tk-map-hint'; hint.textContent = T('addWaypointHint', 'Right-click: add waypoint');
  var yBox = el(); yBox.id = 'tk-map-y';
  var yText = el(); yText.textContent = T('height', 'Map Y');
  var yDown = el('tk-map-b'); yDown.textContent = '-';
  var yUp = el('tk-map-b'); yUp.textContent = '+';
  var yAuto = el('tk-map-b'); yAuto.textContent = T('auto', 'Auto');
  yBox.appendChild(yText); yBox.appendChild(yDown); yBox.appendChild(yUp); yBox.appendChild(yAuto);
  var wLayer = el();
  var toast = el(); toast.id = 'tk-map-toast'; toast.style.display = 'none';
  var toastText = el(); toast.appendChild(toastText);
  bar.appendChild(selfText); bar.appendChild(hoverText); bar.appendChild(hint); bar.appendChild(yBox); bar.appendChild(center);
  gui.appendChild(img); gui.appendChild(wLayer); gui.appendChild(layer); gui.appendChild(bar); gui.appendChild(toast);
)JS"
R"JS(
  var loc = window.__tkMapLocale || '';
  var jp = 'Noto Sans JP', tc = 'Noto Sans TC', sc = 'Noto Sans SC', kr = 'Noto Sans KR', ar = 'Noto Sans AR', latin = 'Noto Sans';
  var order = loc.indexOf('ja') === 0 ? [jp, tc, sc, kr, latin] : loc === 'zh_TW' ? [tc, sc, jp, kr, latin] :
    loc === 'zh_CN' ? [sc, tc, jp, kr, latin] : loc.indexOf('ko') === 0 ? [kr, tc, sc, jp, latin] :
    loc.indexOf('ar_') === 0 ? [ar, latin, kr, tc, sc, jp] : [latin, sc, tc, jp, kr, ar];
  gui.style.setProperty('--localeSpecificNotoSansFonts',
    order.concat(['Noto Sans Mongolian', 'Noto Sans Syriac', 'Noto Sans TamilSupplement']).join(','));
)JS"
R"JS(
  if (!document.body) {
    var body = document.createElement('body'), rootDiv = document.createElement('div');
    rootDiv.id = 'root';
    body.appendChild(rootDiv);
    document.documentElement.appendChild(body);
  }
  document.body.appendChild(gui);

  function W() { return window.innerWidth; }
  function H() { return window.innerHeight; }
  function viewW() { return viewH * W() / H(); }
  function clampH(v) { return Math.max(init.minH, Math.min(init.maxH, v)); }

  function place(node, x, z) {
    node.style.left = ((x - cx) / viewW() + 0.5) * W() + 'px';
    node.style.top = ((z - cz) / viewH + 0.5) * H() + 'px';
  }
)JS"
R"JS(
  function layout() {
    var vw = viewW();
    if (built) {
      img.style.left = ((built.x - built.w / 2 - cx) / vw + 0.5) * W() + 'px';
      img.style.top = ((built.z - built.h / 2 - cz) / viewH + 0.5) * H() + 'px';
      img.style.width = built.w / vw * W() + 'px';
      img.style.height = built.h / viewH * H() + 'px';
    }
    for (var i = 0; i < markers.length; i++) {
      if (markers[i].__x !== undefined) place(markers[i], markers[i].__x, markers[i].__z);
    }
    if (self) place(self, self.__x, self.__z);
    for (var j = 0; j < points.length; j++) {
      if (points[j].__x !== undefined) place(points[j], points[j].__x, points[j].__z);
    }
  }
  function cursorBlock(x, y) {
    return Math.floor(cx + (x / W() - 0.5) * viewW()) + ',' + Math.floor(cz + (y / H() - 0.5) * viewH);
  }
  function sendHover() {
    var text = '';
    if (mouseX >= 0 && mouseY > bar.offsetHeight) text = cursorBlock(mouseX, mouseY);
    if (text !== sentHover) { sentHover = text; send('h:' + text); }
  }
  function sendView() {
    send('v:' + cx.toFixed(2) + ',' + cz.toFixed(2) + ',' + Math.round(viewW()) + ',' + Math.round(viewH));
    layout();
    sendHover();
  }
  function name(id) { return id.replace('minecraft:', '').replace(/_/g, ' '); }
  function showSelf() {
    if (!data.p) return;
    var t = data.p.label;
    if (data.p.b) t += '   ' + name(data.p.b);
    selfText.textContent = t;
  }
  function showHover() {
    var h = data.h;
    if (!h || !sentHover || dragging) { hoverText.textContent = ''; return; }
    var t = h.label;
    if (h.n) t += '   ' + h.n;
    if (h.b) t += '   ' + name(h.b);
    hoverText.textContent = t;
  }
  function setMarkers(list) {
    while (markers.length < list.length) {
      var made = el('tk-map-m', 'img');
      layer.appendChild(made);
      markers.push(made);
    }
    for (var i = 0; i < markers.length; i++) {
      var node = markers[i], m = list[i];
      if (!m) {
        if (node.__x !== undefined) { node.style.display = 'none'; node.__x = undefined; }
        continue;
      }
      if (node.__src !== m.i && images[m.i]) { node.__src = m.i; node.src = images[m.i]; }
      node.className = m.mob ? 'tk-map-m mob' : 'tk-map-m';
      node.style.display = '';
      node.__x = m.x; node.__z = m.z;
    }
  }

)JS"
R"JS(
  function hexRgb(h) { return [parseInt(h.substr(1, 2), 16), parseInt(h.substr(3, 2), 16), parseInt(h.substr(5, 2), 16)]; }
  function shade(c, k, a) {
    var o = [];
    for (var i = 0; i < 3; i++) o.push(Math.round(k >= 0 ? c[i] + (255 - c[i]) * k : c[i] * (1 + k)));
    return 'rgba(' + o[0] + ',' + o[1] + ',' + o[2] + ',' + a + ')';
  }
  function setPoints(list) {
    while (points.length < list.length) {
      var made = el('tk-map-w'), d = el('tk-map-wd'), l = el('tk-map-wl');
      made.appendChild(d); made.appendChild(l);
      made.__d = d; made.__l = l;
      wLayer.appendChild(made);
      points.push(made);
    }
    for (var i = 0; i < points.length; i++) {
      var node = points[i], w = list[i];
      if (!w) {
        if (node.__x !== undefined) { node.style.display = 'none'; node.__x = undefined; }
        continue;
      }
      var key = w.c + (w.f ? '1' : '0') + w.d + w.n;
      if (node.__key !== key) {
        node.__key = key;
        var c = hexRgb(w.c);
        node.__d.style.borderLeftColor = shade(c, 0.5, 1);
        node.__d.style.borderTopColor = shade(c, 0.15, 1);
        node.__d.style.borderRightColor = shade(c, -0.45, 1);
        node.__d.style.borderBottomColor = shade(c, -0.25, 1);
        node.__d.style.backgroundColor = w.f ? 'rgba(0,0,0,0.25)' : shade(c, 0.05, 1);
        node.__l.textContent = w.f ? w.n + (w.d === 'nether' ? T('netherSuffix', ' (Nether)') : T('overworldSuffix', ' (Overworld)')) : w.n;
        node.__l.style.color = !w.f ? '#ffffff' : w.d === 'nether' ? '#ff9e80' : '#9effa8';
      }
      node.style.display = '';
      node.__x = w.x; node.__z = w.z;
    }
)JS"
R"JS(
    for (var j = 0; j < points.length; j++) {
      var lab = points[j].__l;
      if (points[j].__x !== undefined) lab.style.left = (-lab.offsetWidth / 2) + 'px';
    }
  }
  function showToast(t) {
    toastText.textContent = t;
    toast.style.display = '';
    if (toastTimer) clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { toast.style.display = 'none'; toastTimer = 0; }, 2500);
  }
  function showY() {
    if (!data.y) return;
    yText.textContent = data.y.label;
    yAuto.className = data.y.auto ? 'tk-map-b on' : 'tk-map-b';
  }

  window.__tkMapUpdate = function (u) {
    try {
      if (u.imgs) for (var key in u.imgs) images[key] = u.imgs[key];
      if (u.built) built = u.built;
      if (u.p) data.p = u.p;
      data.h = u.h;
      if (u.m) setMarkers(u.m);
      if (u.w) setPoints(u.w);
      if (u.y) { data.y = u.y; showY(); }
      if (u.toast) showToast(u.toast);
      if (u.self) {
        if (!self) { self = el('tk-map-m', 'img'); layer.appendChild(self); }
        if (self.__src !== u.self.i && images[u.self.i]) { self.__src = u.self.i; self.src = images[u.self.i]; }
        self.__x = u.self.x; self.__z = u.self.z;
      }
      layout();
      showSelf();
      showHover();
    } catch (e) { log('update failed: ' + e); }
  };
  function close() {
    if (closing) return;
    closing = true;
    if (gui.parentNode) gui.parentNode.removeChild(gui);
    if (style.parentNode) style.parentNode.removeChild(style);
)JS"
R"JS(
    requestAnimationFrame(function () { requestAnimationFrame(function () { if (!restored) send('close'); }); });
  }
  window.__tkMapClose = close;
)JS"
R"JS(
  window.__tkMapRestore = function (held) {
    closing = true;
    restored = true;
    document.removeEventListener('mousemove', onMouseMove);
    document.removeEventListener('mouseup', onMouseUp);
    document.removeEventListener('keydown', onKeyDown, true);
    if (gui.parentNode) gui.parentNode.removeChild(gui);
    if (style.parentNode) style.parentNode.removeChild(style);
    window.__tkMapUpdate = null;
    window.__tkMapClose = null;
    window.__tkMapDone = false;
    if (!held) return;
)JS"
R"JS(    try {
      var bundle = document.createElement('script');
      bundle.src = document.querySelector('script[src*="/hbui/index-"]').getAttribute('src');
      document.head.appendChild(bundle);
    } catch (e) { log('restore failed: ' + e); }
  };

  gui.addEventListener('mousedown', function (e) {
    if (e.button === 2) {
      e.preventDefault();
      if (e.clientY > bar.offsetHeight) send('w:' + cursorBlock(e.clientX, e.clientY));
      return;
    }
    if (e.button !== 0) return;
    e.preventDefault();
    dragging = {x: e.clientX, y: e.clientY};
    showHover();
  });
  function onMouseMove(e) {
    mouseX = e.clientX; mouseY = e.clientY;
    if (!dragging) { sendHover(); return; }
    cx -= (e.clientX - dragging.x) / W() * viewW();
    cz -= (e.clientY - dragging.y) / H() * viewH;
    dragging.x = e.clientX; dragging.y = e.clientY;
    sendView();
  }
  function onMouseUp() {
    if (!dragging) return;
    dragging = null;
    showHover();
  }
  document.addEventListener('mousemove', onMouseMove);
  document.addEventListener('mouseup', onMouseUp);
  gui.addEventListener('wheel', function (e) {
    e.preventDefault();
    var fx = e.clientX / W() - 0.5, fy = e.clientY / H() - 0.5;
    var wx = cx + fx * viewW(), wz = cz + fy * viewH;
    viewH = clampH(viewH * (e.deltaY > 0 ? 1.25 : 0.8));
    cx = wx - fx * viewW();
    cz = wz - fy * viewH;
    sendView();
  });
  function yButton(node, text) {
    node.addEventListener('mousedown', function (e) {
      e.stopPropagation();
      if (e.button === 0) send('y:' + text);
    });
  }
  yButton(yDown, '-8');
  yButton(yUp, '+8');
  yButton(yAuto, 'auto');
  hint.addEventListener('mousedown', function (e) { e.stopPropagation(); });
  center.addEventListener('mousedown', function (e) {
    e.stopPropagation();
    if (!data.p) return;
    cx = data.p.x; cz = data.p.z;
    sendView();
  });
  function onKeyDown(e) {
    e.preventDefault();
    e.stopImmediatePropagation();
    if (e.repeat) return;
    if (e.keyCode === 27) close();
  }
  document.addEventListener('keydown', onKeyDown, true);

  img.src = init.img;
  sendView();
})();
)JS"
