R"JS(

(function () {
  var E = window.engine;
  if (!E || !document.head || window.__tkGuiDone) return;
  window.__tkGuiDone = true;

  var state = window.__tkGuiInit;
)JS"
R"JS(
  function T(k, en) { return (state && state.tx && state.tx[k]) || en; }
  var gui, style, accStyle;
  var syncRows = {}, syncMods = {};
  var ctx = '';
  var openMods = {}, scrollAt = {};
  var curTab = null;
  var listening = null;
  var closing = false;
  var restored = false;
  var typing = null;
)JS"
R"JS(
  var leftAt = 0;

  function send(s) { try { E.TriggerEvent('tk:' + s); } catch (e) {} }
  function enc(s) { return encodeURIComponent(s).replace(/:/g, '%3A'); }
  function el(cls, text, tag) {
    var d = document.createElement(tag || 'div');
    if (cls) d.className = cls;
    if (text !== undefined && text !== null) d.textContent = text;
    return d;
  }
  function hexRgb(h) { return [parseInt(h.substr(1, 2), 16), parseInt(h.substr(3, 2), 16), parseInt(h.substr(5, 2), 16)]; }
  function rgba(h, a) { var c = hexRgb(h); return 'rgba(' + c[0] + ',' + c[1] + ',' + c[2] + ',' + a + ')'; }
  function mix(h, g, k) {
    var a = hexRgb(h), b = hexRgb(g), o = '#';
    for (var i = 0; i < 3; i++) {
      var v = Math.round(a[i] + (b[i] - a[i]) * k).toString(16);
      o += v.length < 2 ? '0' + v : v;
    }
    return o;
  }

  function css(t) {
    var txt = t.text;
    var dim = rgba(txt, 0.66), soft = rgba(txt, 0.09), softer = rgba(txt, 0.05);
    return [
      '#root{display:none;}',
      '#tk-gui{position:absolute;left:0;top:0;width:100vw;height:100vh;z-index:99999;font-family:"Minecraft Seven v2",var(--localeSpecificNotoSansFonts);background-color:rgba(4,4,12,0);transition:background-color 100ms ease-out;}',
      '#tk-gui.in{background-color:rgba(4,4,12,0.34);}',
      '#tk-gui.closing,#tk-gui.closing .a-col,#tk-gui.closing #b-win{transition-duration:50ms;transition-delay:0ms;}',
      '#tk-gui.closing .a-col,#tk-gui.closing #b-win{opacity:0;}',
      '.i-row{display:flex;flex-direction:row;align-items:center;justify-content:space-between;min-height:3.8vh;padding:0.3vh 0.8vw;color:' + rgba(txt, 0.85) + ';font-size:1.65vh;}',
      '.i-row.off{opacity:0.45;}',
      '.i-l{flex-shrink:1;flex-grow:1;min-width:0;margin-right:0.6vw;overflow-wrap:break-word;word-wrap:break-word;}',
      '.i-row>.sw,.i-row>.btn,.i-row>.r-row{flex-shrink:0;}',
      '.i-split{display:flex;flex-direction:row;flex-wrap:wrap;}',
      '.i-stack{flex-direction:column;align-items:stretch;}',
      '.i-stack>.i-l{margin-right:0;margin-bottom:0.3vh;}',
      '.i-stack>.r-row{width:100%;}',
      '.i-stack>.btn{align-self:flex-end;}',
      '.i-stack>.r-row .txt{flex:1 1 0;width:0;min-width:0;}',
      '.i-tall{flex-direction:column;align-items:stretch;}',
      '.i-head{display:flex;flex-direction:row;justify-content:space-between;}',
      '.i-sec{font-size:1.55vh;padding:0.7vh 0.8vw 0.2vh;}',
      '.i-kids{padding-left:0.7vw;}',
      '.sw{position:relative;width:3.6vh;height:2.1vh;border-radius:1.05vh;background-color:' + rgba(txt, 0.2) + ';transition:background-color 160ms ease-out;}',
      '.kn{position:absolute;left:0.25vh;top:0.25vh;width:1.6vh;height:1.6vh;border-radius:0.8vh;background-color:#ffffff;transition:transform 180ms cubic-bezier(0.34,1.56,0.64,1);}',
      '.on>.sw>.kn,.sw.on>.kn{transform:translateX(1.5vh);}',
      '.btn{padding:0.45vh 0.8vw;min-width:3.5vw;display:flex;flex-direction:row;justify-content:center;color:' + txt + ';font-size:1.55vh;background-color:' + soft + ';border-radius:5px;white-space:nowrap;transition:background-color 120ms ease-out;}',
      '.seg{display:flex;flex-direction:row;flex-wrap:wrap;justify-content:flex-end;flex-shrink:1;}',
      '.seg .btn{margin-left:0.25vw;margin-bottom:0.2vh;min-width:0;}',
      '.cyc-b{flex-direction:column;align-items:center;}',
      '.cyc-s{height:0;overflow:hidden;}',
      '.sl{position:relative;height:1.8vh;margin-top:0.5vh;}',
      '.sl-b{position:absolute;left:0;top:0.65vh;width:100%;height:0.5vh;border-radius:0.25vh;background-color:' + rgba(txt, 0.18) + ';}',
      '.sl-f{position:absolute;left:0;top:0;height:100%;border-radius:0.25vh;}',
      '.sl-t{position:absolute;top:0.5vh;width:0.3vh;height:0.8vh;margin-left:-0.15vh;border-radius:0.15vh;background-color:' + rgba(txt, 0.5) + ';}',
      '.sl-k{position:absolute;top:0.1vh;width:1.6vh;height:1.6vh;margin-left:-0.8vh;border-radius:0.8vh;background-color:#ffffff;transition:transform 100ms ease-out;}',
      '.sl:hover .sl-k{transform:scale(1.2);}',
      '.txt{width:9vw;height:2.8vh;padding-left:0.4vw;color:' + txt + ';font-size:1.55vh;font-family:inherit;background-color:' + rgba(txt, 0.1) + ';border-width:1px;border-style:solid;border-color:' + rgba(txt, 0.2) + ';border-radius:4px;}',
      '.swatch{width:2.2vh;height:2.2vh;margin-right:0.4vw;border-radius:4px;border-width:1px;border-style:solid;border-color:' + rgba(txt, 0.3) + ';}',
      '.r-row{display:flex;flex-direction:row;align-items:center;}',
      '.fold{height:0;overflow:hidden;background-color:rgba(0,0,0,0.2);transition:height 200ms ease-out;}',
      '.fold.auto{height:auto;}',
      '.scr{overflow:hidden;}',
      '.scr-i{transition:transform 130ms ease-out;}',
      '.a-col{position:absolute;width:15vw;border-radius:8px;box-shadow:0 8px 28px rgba(0,0,0,0.5);opacity:0;transform:translateY(-1.2vh);transition:transform 90ms ease-out,opacity 90ms ease-out;}',
      '#tk-gui.in .a-col{opacity:1;transform:translateY(0);}',
)JS"
R"JS(      '.a-col>.scr{border-radius:0 0 8px 8px;}',
      '.a-head{display:flex;flex-direction:row;align-items:center;height:4.2vh;padding-left:0.9vw;color:#ffffff;font-size:2vh;border-radius:8px 8px 0 0;}',
      '.a-mod{display:flex;flex-direction:row;align-items:center;justify-content:space-between;height:3.5vh;padding:0 0.7vw 0 0.9vw;color:' + dim + ';font-size:1.7vh;transition:background-color 130ms ease-out,color 130ms ease-out,padding-left 130ms ease-out;}',
      '.a-mod:hover{background-color:' + soft + ';padding-left:1.2vw;}',
      '.a-mod.on{color:' + txt + ';}',
      '.a-mod.na{opacity:0.4;}',
      '.chev{color:' + rgba(txt, 0.5) + ';font-size:1.5vh;transition:transform 180ms ease-out;}',
      '.open>.chev{transform:rotate(90deg);}',
      '#b-win{position:absolute;left:14vw;top:9vh;width:72vw;height:80vh;display:flex;flex-direction:row;border-radius:14px;box-shadow:0 14px 56px rgba(0,0,0,0.55);overflow:hidden;opacity:0;transform:translateY(1vh) scale(0.98);transition:transform 90ms ease-out,opacity 90ms ease-out;}',
      '#tk-gui.in #b-win{opacity:1;transform:translateY(0) scale(1);}',
      '#b-side{position:relative;width:14vw;height:80vh;}',
      '#b-title{display:flex;flex-direction:row;align-items:center;height:8vh;padding-left:1.2vw;color:' + txt + ';font-size:2.8vh;}',
      '#b-mark{position:absolute;left:0.5vw;top:8vh;width:13vw;height:5.2vh;border-radius:8px;transition:transform 260ms cubic-bezier(0.34,1.4,0.64,1);}',
      '.b-tab{position:relative;display:flex;flex-direction:row;align-items:center;height:5.2vh;padding-left:1.4vw;color:' + dim + ';font-size:1.95vh;transition:color 160ms ease-out;}',
      '.b-tab:hover{color:' + txt + ';}',
      '.b-tab.sel{color:#ffffff;}',
      '#b-edit{position:absolute;left:0.8vw;bottom:1.2vh;width:12.4vw;height:4.4vh;min-width:0;padding:0;align-items:center;font-size:1.85vh;}',
      '#b-body{position:relative;width:58vw;height:80vh;overflow:hidden;}',
      '.b-page{position:absolute;left:0;top:0;width:58vw;height:80vh;opacity:0;transform:translateX(3vw);transition:transform 260ms cubic-bezier(0.22,1,0.36,1),opacity 200ms ease-out;}',
      '.b-page.show{opacity:1;transform:translateX(0);}',
      '.b-h{display:flex;flex-direction:row;align-items:center;height:8vh;padding-left:1.6vw;color:' + txt + ';font-size:2.7vh;}',
      '.b-list{width:58vw;height:72vh;}',
      '.b-card{width:54.8vw;margin:0 1.6vw 0.7vh 1.6vw;background-color:' + softer + ';border-radius:8px;overflow:hidden;}',
      '.b-mod{display:flex;flex-direction:row;align-items:center;justify-content:space-between;height:5vh;padding:0 1.2vw;color:' + rgba(txt, 0.85) + ';font-size:1.95vh;transition:background-color 130ms ease-out;}',
      '.b-mod:hover{background-color:' + soft + ';}',
      '.b-left{display:flex;flex-direction:row;align-items:center;}',
      '.b-left .chev{margin-right:0.6vw;}',
      '.b-mod.open .chev{transform:rotate(90deg);}',
      '.b-mod.na{opacity:0.4;}',
      '.b-empty{padding:2vh 1.6vw;color:' + dim + ';font-size:1.8vh;}',
      '.pg-sub{height:4vh;padding:0 1.2vw;color:' + dim + ';font-size:1.35vh;overflow:hidden;}',
      '.pg-pv{position:absolute;left:1vw;top:13vh;width:12vw;display:flex;flex-direction:column;align-items:center;}',
      '.pg-pv-box{width:12vw;height:16vw;border-radius:8px;background-color:' + softer + ';}',
      '.pg-pv-img{width:12vw;height:16vw;}',
      '.pg-pv-l{width:12vw;margin-top:0.8vh;color:' + dim + ';font-size:1.35vh;text-align:center;overflow-wrap:break-word;word-wrap:break-word;}',
      '.pg-back{position:absolute;bottom:2vh;left:1vw;}',
      '.pg-list{padding:0 1.4vw;width:55.2vw;}',
      '.pg-row{display:flex;flex-direction:row;align-items:center;padding:0.7vh 0.8vw;margin-bottom:0.5vh;background-color:' + softer + ';border-radius:6px;color:' + txt + ';font-size:1.65vh;}',
      '.pg-left{flex:1 1 0;min-width:0;margin-right:0.6vw;overflow:hidden;}',
      '.pg-name{overflow:hidden;text-overflow:ellipsis;white-space:nowrap;}',
      '.pg-small{color:' + dim + ';font-size:1.35vh;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;}',
      '.pg-dot{width:1.5vh;height:1.5vh;flex-shrink:0;margin-right:0.5vw;}',
      '.pg-btns,.pg-grid,.pg-table{display:flex;flex-direction:row;align-items:center;}',
      '.pg-btns>.btn{flex:1 1 0;margin:0.3vh 0.2vw;min-width:0;}',
      '.pg-wrap{flex-wrap:wrap;}.pg-wrap>.btn{flex:0 0 auto;padding:0.45vh 0.8vw;}',
      '.pg-row>.seg{flex-shrink:0;}',
      '.pg-grid>.i-row{flex:1 1 0;min-width:0;flex-direction:column;align-items:stretch;}',
      '.pg-grid .i-l{margin-bottom:0.4vh;}',
      '.pg-grid .r-row{width:100%;}',
      '.pg-grid .txt{flex:1 1 0;min-width:0;width:0;}',
      '.pg-table{padding:0.4vh 0.5vw;color:' + txt + ';font-size:1.45vh;}',
      '.pg-cells{display:flex;flex-direction:row;flex:1 1 0;min-width:0;}',
      '.pg-cell{min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;padding-right:0.3vw;}',
      '.pg-table>.pg-x{width:3vw;flex-shrink:0;}',
      '.pg-sw{display:flex;flex-direction:row;flex-wrap:wrap;}',
      '.pg-sw>.btn{width:11.5%;min-width:0;margin:0.3vh 0.2vw;font-size:1.25vh;padding:0.5vh 0;}',
      '.pg-sw .swatch{width:1.3vh;height:1.3vh;}',
      '.pg-aqua{color:#55ffff;}.pg-green{color:#55ff55;}.pg-red{color:#ff5555;}.pg-gold{color:#ffaa00;}.pg-purple{color:#ff55ff;}.pg-gray{color:' + dim + ';}'
    ].join('');
  }
)JS"
R"JS(

  function bindFold(fold, inner) {
    var isOpen = false;
    function set(open) {
      isOpen = open;
      if (open) {
        fold.classList.remove('auto');
        requestAnimationFrame(function () {
          if (!isOpen) return;
          fold.style.height = inner.offsetHeight + 'px';
          setTimeout(function () {
            if (!isOpen) return;
            fold.classList.add('auto');
            fold.style.height = '';
          }, 210);
        });
      } else {
        fold.style.height = inner.offsetHeight + 'px';
        fold.classList.remove('auto');
        requestAnimationFrame(function () { requestAnimationFrame(function () { if (!isOpen) fold.style.height = '0px'; }); });
      }
    }
    set.mark = function () { isOpen = true; };
    return set;
  }

  function scroller(outer, inner, key) {
    var y = scrollAt[key] || 0;
    function clamp() {
      if (!inner.offsetHeight || !outer.offsetHeight) return;
      var max = Math.max(0, inner.offsetHeight - outer.offsetHeight);
      if (y > max) y = max;
      if (y < 0) y = 0;
      scrollAt[key] = y;
      inner.style.transform = 'translateY(' + (-y) + 'px)';
    }
    if (y) setTimeout(clamp, 0);
    outer.addEventListener('wheel', function (e) {
      y += e.deltaY > 0 ? 60 : -60;
      clamp();
      e.preventDefault();
      e.stopPropagation();
    });
    return clamp;
  }

)JS"
R"JS(
  function narrow() { return state.layout === 0 && !state.page; }

)JS"
R"JS(
  function choiceSlider(it) {
    var row = el('i-row i-tall'), head = el('i-head'), vt = el('', '');
    if (it.a === false) row.classList.add('off');
    head.appendChild(el('i-l', it.l)); head.appendChild(vt); row.appendChild(head);
    var sl = el('sl'), bar = el('sl-b'), fill = el('sl-f'), knob = el('sl-k'), last = it.cs.length - 1, dragging = false;
    bar.appendChild(fill); sl.appendChild(bar);
    for (var i = 0; i <= last; i++) { var t = el('sl-t'); t.style.left = (last ? i * 100 / last : 0) + '%'; sl.appendChild(t); }
    sl.appendChild(knob); row.appendChild(sl);
    function paint(c) {
      var k = last ? c / last : 0;
      fill.style.width = (k * 100) + '%';
      knob.style.left = (k * 100) + '%';
      vt.textContent = it.cs[c] || '';
    }
    function pick(e) {
      var r = sl.getBoundingClientRect();
      var c = Math.round(Math.max(0, Math.min(1, (e.clientX - r.left) / r.width)) * last);
      if (c === it.c) return;
      it.c = c; paint(c);
      send('c:' + it.id + ':' + c);
    }
    sl.addEventListener('mousedown', function (e) {
      e.stopPropagation();
      if (it.a === false) return;
      dragging = true; pick(e);
      function mv(ev) { pick(ev); }
      function up() { dragging = false; document.removeEventListener('mousemove', mv); document.removeEventListener('mouseup', up); }
      document.addEventListener('mousemove', mv);
      document.addEventListener('mouseup', up);
    });
    syncRows[ctx + it.id] = function (n) { it = n; if (!dragging) paint(n.c); };
    syncRows[ctx + it.id](it);
    return row;
  }

)JS"
R"JS(
  function label(text) {
    if (!text || /\s/.test(text) || text.length < 16 || !/[a-z][A-Z]/.test(text)) return el('i-l', text);
    var box = el('i-l i-split');
    text.split(/(?=[A-Z])/).forEach(function (part) { box.appendChild(el('', part)); });
    return box;
  }

)JS"
R"JS(
  function itemRow(it) {
    var key = ctx + it.id, row = itemRowOf(it), sync = syncRows[key];
    if (sync) syncRows[key] = function (n) { row.classList.toggle('off', n.a === false); sync(n); };
    if (narrow() && /^(cyc|key|act|page)$/.test(it.k) && !it.sl) fitLater(row);
    return row;
  }

)JS"
R"JS(
  var fitRows = [];
  function fitLater(row) {
    fitRows.push(row);
    if (fitRows.length > 1) return;
    requestAnimationFrame(function () { requestAnimationFrame(function () {
      var list = fitRows; fitRows = [];
      list.forEach(function (r) {
        var lab = r.firstChild, b = r.lastChild;
        if (lab && b && lab.offsetHeight && b.offsetHeight && lab.offsetHeight > b.offsetHeight * 1.1) r.classList.add('i-stack');
      });
    }); });
  }
  function itemRowOf(it) {
    var row;
    function na(r) { if (it.a === false) r.classList.add('off'); }
    if (it.k === 'sub') {
      row = el('');
      row.appendChild(el('i-sec', it.l));
      var kids = el('i-kids');
      it.items.forEach(function (c) { kids.appendChild(itemRow(c)); });
      row.appendChild(kids);
      return row;
    }
    if (it.k === 'tgl') {
      row = el('i-row'); row.appendChild(label(it.l));
      var sw = el('sw'); sw.appendChild(el('kn')); row.appendChild(sw); na(row);
      row.addEventListener('mousedown', function (e) {
        e.stopPropagation();
        if (it.a === false) return;
        row.classList.toggle('on');
        send('a:' + it.id);
      });
      syncRows[ctx + it.id] = function (n) { it = n; row.classList.toggle('on', !!n.on); };
      syncRows[ctx + it.id](it);
      return row;
    }
    if (it.k === 'cyc' && it.cs && it.sl) return choiceSlider(it);
    if (it.k === 'cyc') {
      row = el('i-row'); row.appendChild(label(it.l)); na(row);
)JS"
R"JS(      if (it.cs && narrow()) {
        var cb = el('btn cyc-b'), cv = el('', '');
        cb.appendChild(cv);
        it.cs.forEach(function (c) { cb.appendChild(el('cyc-s', c)); });
        cb.addEventListener('mousedown', function (e) {
          e.stopPropagation();
          if (it.a === false) return;
          var n = it.cs.length, next = ((it.c || 0) + (e.button === 2 ? n - 1 : 1)) % n;
          it.c = next; cv.textContent = it.cs[next];
          send('c:' + it.id + ':' + next);
        });
        row.appendChild(cb);
        syncRows[ctx + it.id] = function (n) { it = n; cv.textContent = n.cs[n.c] || n.v; };
      } else if (it.cs) {
        var seg = el('seg'), btns = [];
        it.cs.forEach(function (c, i) {
          var b = el('btn', c);
          b.addEventListener('mousedown', function (e) {
            e.stopPropagation();
            if (it.a === false) return;
            send('c:' + it.id + ':' + i);
          });
          seg.appendChild(b); btns.push(b);
        });
        row.appendChild(seg);
        syncRows[ctx + it.id] = function (n) { it = n; btns.forEach(function (b, i) { b.classList.toggle('sel', i === n.c); }); };
      } else {
        var cy = el('btn', it.v);
        cy.addEventListener('mousedown', function (e) { e.stopPropagation(); send('a:' + it.id); });
        row.appendChild(cy);
        syncRows[ctx + it.id] = function (n) { it = n; cy.textContent = n.v; };
      }
      syncRows[ctx + it.id](it);
      return row;
    }
    if (it.k === 'key') {
      row = el('i-row'); row.appendChild(label(it.l)); na(row);
      var kb = el('btn', it.v || T('none', 'None'));
      kb.addEventListener('mousedown', function (e) {
        e.stopPropagation();
        if (e.button === 2) { send('k:' + it.id + ':'); return; }
        startListen(kb, it);
      });
      row.appendChild(kb);
      syncRows[ctx + it.id] = function (n) { it = n; if (!listening || listening.btn !== kb) kb.textContent = n.v || T('none', 'None'); };
      return row;
    }
    if (it.k === 'num') {
      var ranged = it.max > it.min;
      if (!ranged) {
        row = el('i-row'); row.appendChild(label(it.l)); na(row);
        var rr = el('r-row'), minus = el('btn', '-'), val = el('', ''), plus = el('btn', '+');
        val.style.margin = '0 0.5vw';
        function step(d) { return function (e) { e.stopPropagation(); send('n:' + it.id + ':' + (it.n + d * (it.int ? 1 : 0.1))); }; }
        minus.addEventListener('mousedown', step(-1)); plus.addEventListener('mousedown', step(1));
        rr.appendChild(minus); rr.appendChild(val); rr.appendChild(plus); row.appendChild(rr);
        syncRows[ctx + it.id] = function (n) { it = n; val.textContent = n.int ? String(Math.round(n.n)) : (Math.round(n.n * 100) / 100); };
        syncRows[ctx + it.id](it);
        return row;
      }
      row = el('i-row i-tall'); na(row);
      var head = el('i-head'), vt = el('', ''); head.appendChild(label(it.l)); head.appendChild(vt); row.appendChild(head);
      var sl = el('sl'), bar = el('sl-b'), fill = el('sl-f'), knob = el('sl-k');
      bar.appendChild(fill); sl.appendChild(bar); sl.appendChild(knob); row.appendChild(sl);
      var dragging = false;
      function paint(v) {
        var k = (v - it.min) / (it.max - it.min);
        k = Math.max(0, Math.min(1, k));
        fill.style.width = (k * 100) + '%';
        knob.style.left = (k * 100) + '%';
        vt.textContent = it.int ? String(Math.round(v)) : String(Math.round(v * 100) / 100);
      }
      function pick(e) {
        var r = sl.getBoundingClientRect();
        var k = Math.max(0, Math.min(1, (e.clientX - r.left) / r.width));
        var v = it.min + (it.max - it.min) * k;
        if (it.int) v = Math.round(v);
        paint(v);
        send('n:' + it.id + ':' + v);
      }
      sl.addEventListener('mousedown', function (e) {
        e.stopPropagation();
        if (it.a === false) return;
        dragging = true; pick(e);
        function mv(ev) { pick(ev); }
        function up() { dragging = false; document.removeEventListener('mousemove', mv); document.removeEventListener('mouseup', up); }
        document.addEventListener('mousemove', mv);
        document.addEventListener('mouseup', up);
      });
      syncRows[ctx + it.id] = function (n) { it = n; if (!dragging) paint(n.n); };
      syncRows[ctx + it.id](it);
      return row;
    }
    if (it.k === 'txt') {
      row = el('i-row' + (narrow() ? ' i-stack' : '')); row.appendChild(label(it.l)); na(row);
      var rt = el('r-row'), swatch = null;
      if (it.color) { swatch = el('swatch'); rt.appendChild(swatch); }
      var input = document.createElement('input');
      input.type = 'text'; input.className = 'txt'; input.value = it.v;
      input.addEventListener('mousedown', function (e) { e.stopPropagation(); typing = input; });
      input.addEventListener('focus', function () { typing = input; });
      function commit() { if (input.value !== it.v) { send('t:' + it.id + ':' + enc(input.value)); it.v = input.value; } }
      input.__tkCommit = commit;
      input.addEventListener('blur', function () { commit(); if (typing === input) typing = null; leftAt = Date.now(); });
      input.addEventListener('change', commit);
      if (swatch) input.addEventListener('input', function () { if (/^#?[0-9a-f]{6}$/i.test(input.value)) commit(); });
      rt.appendChild(input); row.appendChild(rt);
      syncRows[ctx + it.id] = function (n) {
        it = n;
        if (typing !== input && document.activeElement !== input) input.value = n.v;
        if (swatch) swatch.style.backgroundColor = n.v.charAt(0) === '#' ? n.v : '#' + n.v;
      };
      syncRows[ctx + it.id](it);
      return row;
    }
    row = el('i-row'); row.appendChild(label(it.l)); na(row);
    var ab = el('btn', it.k === 'page' ? T('open', 'Open') : (it.v || T('run', 'Run')));
    var pageModule = it.mod;
    ab.addEventListener('mousedown', function (e) {
      e.stopPropagation();
      if (it.a === false) return;
      if (it.k === 'page') send('p:' + enc(pageModule)); else send('a:' + it.id);
    });
    row.appendChild(ab);
    syncRows[ctx + it.id] = function (n) { it = n; };
    return row;
  }
)JS"
R"JS(

  function modSub(mod) {
    var fold = el('fold'), inner = el(''), myCtx = ctx, built = false;
    function fill() {
      if (built) return;
      built = true;
      var was = ctx;
      ctx = myCtx;
      mod.items.forEach(function (it) {
        (function tag(x) { x.mod = mod.name; if (x.items) x.items.forEach(tag); })(it);
        inner.appendChild(itemRow(it));
      });
      ctx = was;
    }
    fold.appendChild(inner);
    var key = ctx + mod.id, open = !!openMods[key], setFold = bindFold(fold, inner);
    if (open) { fill(); fold.classList.add('auto'); setFold.mark(); }
    return {
      fold: fold, empty: mod.items.length === 0, open: open,
      toggle: function () { open = !open; openMods[key] = open; if (open) fill(); setFold(open); return open; },
      update: function (latest) { if (!built && mod.items.length) mod = latest; }
    };
  }

  function toggleMod(mod, row) {
    if (mod.a === false || !mod.tid) return;
    row.classList.toggle('on');
    send('a:' + mod.tid);
  }

  function buildPanels() {
    var cats = state.cats.filter(function (c) { return c.mods.length > 0; });
    var n = cats.length, width = n > 6 ? 13.2 : 15, gap = (100 - n * width) / (n + 1);
    cats.forEach(function (c, i) {
      ctx = c.name === 'Favorites' ? 'f' : '';
      var col = el('a-col');
      col.style.width = width + 'vw';
      var pos = state.pos[c.name];
      col.style.left = (pos ? pos[0] : gap + i * (width + gap)) + 'vw';
      col.style.top = (pos ? pos[1] : 5) + 'vh';
      col.style.transitionDelay = (i * 10) + 'ms';
      var head = el('a-head', c.t || c.name);
      head.addEventListener('mousedown', function (e) {
        e.stopPropagation();
        col.style.transition = 'none';
        var sx = e.clientX, sy = e.clientY, ox = col.offsetLeft, oy = col.offsetTop;
        function mv(ev) { col.style.left = (ox + ev.clientX - sx) + 'px'; col.style.top = (oy + ev.clientY - sy) + 'px'; }
        function up() {
          document.removeEventListener('mousemove', mv); document.removeEventListener('mouseup', up);
          var x = col.offsetLeft * 100 / window.innerWidth, y = col.offsetTop * 100 / window.innerHeight;
          col.style.left = x + 'vw'; col.style.top = y + 'vh';
          send('P:' + enc(c.name) + ':' + x.toFixed(2) + ',' + y.toFixed(2));
          col.style.transition = '';
        }
        document.addEventListener('mousemove', mv);
        document.addEventListener('mouseup', up);
      });
      col.appendChild(head);
      var scr = el('scr'), lst = el('scr-i');
      scr.style.maxHeight = '84vh';
      var clamp = scroller(scr, lst, c.name);
      c.mods.forEach(function (m) {
        var row = el('a-mod' + (m.on ? ' on' : '') + (m.a === false ? ' na' : ''));
        row.appendChild(el('', m.t || m.name));
)JS"
R"JS(
        var chev = el('chev', m.items.length && !m.open ? '>' : '');
        row.appendChild(chev);
        var sub = modSub(m.open ? {id: m.id, name: m.name, items: []} : m);
        if (sub.open) row.classList.add('open');
        row.addEventListener('mousedown', function (e) {
          e.stopPropagation();
          if (e.button === 2) {
            if (sub.empty) return;
            row.classList.toggle('open', sub.toggle());
            setTimeout(clamp, 240);
          } else if (m.page) { if (e.button === 0 && m.a !== false) send('p:' + enc(m.page)); }
          else if (m.open) send('hudeditor');
          else toggleMod(m, row);
        });
        syncMods[ctx + m.id] = function (n) { m = n; sub.update(n); row.classList.toggle('on', !!n.on); row.classList.toggle('na', n.a === false); };
        lst.appendChild(row); lst.appendChild(sub.fold);
      });
      scr.appendChild(lst); col.appendChild(scr);
      gui.appendChild(col);
    });
  }

  function buildWindow() {
    var win = el(''); win.id = 'b-win';
    var side = el(''); side.id = 'b-side';
    var title = el('', 'Tsukuyomi'); title.id = 'b-title';
    var mark = el(''); mark.id = 'b-mark';
    var body = el(''); body.id = 'b-body';
    side.appendChild(title); side.appendChild(mark);
    var pages = [], tabs = [], fills = [], cur = -1;
)JS"
R"JS(
    var editor = null;
    var cats = state.cats.map(function (c) {
      return { name: c.name, t: c.t, mods: c.mods.filter(function (m) { if (m.open) editor = m; return !m.open; }) };
    });
    if (editor) cats.push({ name: editor.name, t: editor.t, mods: [editor], opens: true });
    var want = curTab || state.tab;
    cats.forEach(function (c, i) { if (c.name === want && !c.opens) cur = i; });
    if (cur < 0) cats.forEach(function (c, i) { if (cur < 0 && c.mods.length) cur = i; });
    if (cur < 0) cur = 0;
    curTab = cats[cur].name;
    mark.style.transform = 'translateY(' + (cur * 5.2) + 'vh)';
    cats.forEach(function (c, i) {
      ctx = c.name === 'Favorites' ? 'f' : '';
      var tab = c.opens ? el('btn', c.t || c.name) : el('b-tab' + (i === cur ? ' sel' : ''), c.t || c.name);
      if (c.opens) tab.id = 'b-edit';
      tab.addEventListener('mousedown', function (e) {
        e.stopPropagation();
        if (c.opens && e.button !== 2) send('hudeditor'); else select(i);
      });
      side.appendChild(tab); tabs.push(tab);
      var page = el('b-page' + (i === cur ? ' show' : ''));
      if (i !== cur) page.style.display = 'none';
      body.appendChild(page); pages.push(page);
      fills.push(function () {
      var was = ctx;
      ctx = c.name === 'Favorites' ? 'f' : '';
      page.appendChild(el('b-h', c.t || c.name));
      var scr = el('scr b-list'), lst = el('scr-i');
      var clamp = scroller(scr, lst, c.name);
      if (!c.mods.length) lst.appendChild(el('b-empty', T('noFavorites', 'No favorites yet. Turn on Favorite in a module.')));
      c.mods.forEach(function (m) {
        var card = el('b-card');
)JS"
R"JS(        var row = el('b-mod' + (m.a === false ? ' na' : ''));
        var left = el('b-left');
        left.appendChild(el('chev', m.items.length ? '>' : ''));
        left.appendChild(el('', m.t || m.name));
        row.appendChild(left);
        var sw = el('sw' + (m.on ? ' on' : '')); sw.appendChild(el('kn')); if (!m.open && !m.page) row.appendChild(sw);
        var sub = modSub(m);
        if (sub.open) row.classList.add('open');
        sw.addEventListener('mousedown', function (e) {
          e.stopPropagation();
          if (e.button !== 0 || m.a === false || !m.tid) return;
          sw.classList.toggle('on');
          send('a:' + m.tid);
        });
        row.addEventListener('mousedown', function (e) {
          e.stopPropagation();
          if (m.page) { if (e.button === 0 && m.a !== false) send('p:' + enc(m.page)); return; }
          if (sub.empty) return;
          row.classList.toggle('open', sub.toggle());
          setTimeout(clamp, 240);
        });
        syncMods[ctx + m.id] = function (n) { m = n; sub.update(n); sw.classList.toggle('on', !!n.on); row.classList.toggle('na', n.a === false); };
        card.appendChild(row); card.appendChild(sub.fold);
        lst.appendChild(card);
      });
      scr.appendChild(lst); page.appendChild(scr);
      ctx = was;
      });
    });
    function fillPage(i) { if (fills[i]) { var f = fills[i]; fills[i] = null; f(); applyValues(); } }
    fillPage(cur);
    function select(i) {
      if (i === cur) return;
      fillPage(i);
      var dir = i > cur, from = pages[cur], to = pages[i], fromIndex = i;
      tabs[cur].classList.remove('sel');
      if (!cats[i].opens) tabs[i].classList.add('sel');
      mark.style.display = cats[i].opens ? 'none' : '';
      if (!cats[i].opens) mark.style.transform = 'translateY(' + (i * 5.2) + 'vh)';
      setTimeout(function () { if (cur === fromIndex && from !== pages[cur]) from.style.display = 'none'; }, 260);
      to.style.display = 'flex';
      to.style.transition = 'none';
      to.style.transform = 'translateX(' + (dir ? '3vw' : '-3vw') + ')';
      from.classList.remove('show');
      from.style.transform = 'translateX(' + (dir ? '-3vw' : '3vw') + ')';
      requestAnimationFrame(function () { requestAnimationFrame(function () {
        to.style.transition = '';
        to.style.transform = '';
        to.classList.add('show');
      }); });
      cur = i;
      if (cats[i].opens) return;
      curTab = cats[i].name;
      send('T:' + enc(curTab));
    }
    win.appendChild(side); win.appendChild(body); gui.appendChild(win);
  }

)JS"
R"JS(

  var syncPage = null;
  function pageShape(r) {
    if (r.k === 'grid') return r.k + r.items.map(pageShape).join('|');
    if (r.k === 'btns' || r.k === 'sw') return r.k + r.items.length;
    if (r.k === 'row') return r.k + r.btns.length + !!r.dot;
    if (r.k === 'tr') return r.k + r.cells.length + !!r.btn;
    return r.k + (r.id || '') + (r.cs ? JSON.stringify(r.cs) : '') +
      (r.k === 'num' ? (r.max > r.min ? 'slider' : 'step') : '') +
      (r.items ? r.items.map(pageShape).join('|') : '');
  }
  function paintText(node, text, base, color) {
    node.textContent = text || '';
    node.className = base + (color ? ' pg-' + color : '');
  }
  function pageButton(b, swatch) {
    var node = el('btn'), label = el(''), chip;
    if (swatch) { chip = el('swatch'); node.appendChild(chip); }
    node.appendChild(label);
    node.addEventListener('mousedown', function (e) {
      e.stopPropagation();
      if (!b.dis) send('x:' + enc(b.x));
    });
    function update(n) {
      b = n;
      paintText(label, n.l, '', swatch ? '' : n.c);
      node.classList.toggle('sel', !!n.sel);
      node.style.opacity = n.dis ? '0.45' : '1';
      if (chip) chip.style.backgroundColor = n.c;
    }
    update(b);
    return {node:node, update:update};
  }
  function pageRow(r) {
    var node, update, parts = [], label, small, dot;
    if (r.k === 'h' || r.k === 't') {
      node = el(r.k === 'h' ? 'i-sec' : 'i-row');
      update = function (n) { paintText(node, n.l, n.k === 'h' ? 'i-sec' : 'i-row', n.c); };
    } else if (r.k === 'btns' || r.k === 'sw') {
      node = el(r.k === 'sw' ? 'pg-sw' : 'pg-btns' + (r.wrap ? ' pg-wrap' : ''));
      r.items.forEach(function (b) { var part = pageButton(b, r.k === 'sw'); node.appendChild(part.node); parts.push(part); });
      update = function (n) { n.items.forEach(function (b, i) { parts[i].update(b); }); };
    } else if (r.k === 'row') {
      node = el('pg-row');
      if (r.dot) { dot = el('pg-dot'); node.appendChild(dot); }
      var left = el('pg-left'); label = el('pg-name'); small = el('pg-small');
      left.appendChild(label); left.appendChild(small); node.appendChild(left);
      var seg = el('seg');
      r.btns.forEach(function (b) { var part = pageButton(b); seg.appendChild(part.node); parts.push(part); });
      node.appendChild(seg);
      update = function (n) {
        paintText(label, n.l, 'pg-name', n.c); small.textContent = n.s || '';
        small.style.display = n.s ? 'flex' : 'none';
        if (dot) dot.style.backgroundColor = n.dot;
        n.btns.forEach(function (b, i) { parts[i].update(b); });
      };
    } else if (r.k === 'tr') {
      node = el('pg-table'); var cells = el('pg-cells'), x = el('pg-x'), btn = r.btn ? pageButton(r.btn) : null;
      r.cells.forEach(function () { var c = el('pg-cell'); cells.appendChild(c); parts.push(c); });
      node.appendChild(cells); if (btn) x.appendChild(btn.node); node.appendChild(x);
      update = function (n) {
        node.classList.toggle('pg-hdr', !!n.hdr);
        n.cells.forEach(function (c, i) { paintText(parts[i], c.t, 'pg-cell', c.c); parts[i].style.width = n.w[i] + '%'; });
        if (btn) btn.update(n.btn);
      };
    } else if (r.k === 'grid') {
      node = el('pg-grid');
      r.items.forEach(function (one) { var part = pageRow(one); node.appendChild(part.node); parts.push(part); });
      update = function (n) { n.items.forEach(function (one, i) { parts[i].update(one); }); };
    } else if (r.k === 'inp') {
      node = el('i-row'); label = el('i-l', r.l); node.appendChild(label);
      var input = el('txt', null, 'input'); input.type = 'text'; input.value = r.v;
      var inputWrap = el('r-row'); inputWrap.appendChild(input); node.appendChild(inputWrap);
      function commit() { if (input.value !== r.v) { send('x:' + enc(r.x + ':' + input.value)); r.v = input.value; } }
      input.__tkCommit = commit;
      input.addEventListener('focus', function () { typing = input; });
      input.addEventListener('mousedown', function (e) { e.stopPropagation(); typing = input; });
      input.addEventListener('blur', function () { commit(); if (typing === input) typing = null; leftAt = Date.now(); });
      input.addEventListener('change', commit);
)JS"
R"JS(
      input.__tkEnter = function () {
        if (!r.go) { if (typing === input) leaveField(); return; }
        commit(); send('x:' + enc(r.go + ':')); input.value = ''; r.v = '';
      };
      update = function (n) { r = n; label.textContent = n.l; if (typing !== input && document.activeElement !== input) input.value = n.v; };
    } else {
      var saved = syncRows; syncRows = {};
      node = itemRow(r); var own = syncRows; syncRows = saved;
      update = function (n) {
        function apply(one) {
          if (own[ctx + one.id]) own[ctx + one.id](one);
          if (one.items) one.items.forEach(apply);
        }
        node.classList.toggle('off', n.a === false); apply(n);
      };
    }
    update(r);
    return {node:node, update:update, shape:pageShape(r)};
  }
  function buildPage() {
    ctx = 'page:';
    var p = state.page, win = el(''), side = el(''), body = el('');
    win.id = 'b-win'; side.id = 'b-side'; body.id = 'b-body';
    var title = el('', p.title); title.id = 'b-title'; side.appendChild(title);
    var sub = el('pg-sub', p.sub); side.appendChild(sub);
)JS"
R"JS(    var pv = null, pvImg = null, pvLabel = null;
    if (p.preview) {
      pv = el('pg-pv'); var pvBox = el('pg-pv-box'); pvImg = el('pg-pv-img', null, 'img'); pvLabel = el('pg-pv-l');
      pvImg.style.display = 'none'; pvBox.appendChild(pvImg); pv.appendChild(pvBox); pv.appendChild(pvLabel); side.appendChild(pv);
    }
    var mark = el(''); mark.id = 'b-mark'; mark.style.top = '12vh'; side.appendChild(mark);
    var tabs = [];
    if (p.tabs.length > 1) p.tabs.forEach(function (t) {
      var node = el('b-tab', t.l); side.appendChild(node); tabs.push(node);
      node.addEventListener('mousedown', function (e) { e.stopPropagation(); send('g:' + enc(t.id)); });
    });
    else mark.style.display = 'none';
    var back = el('btn pg-back', T('back', '< Back')); side.appendChild(back);
    back.addEventListener('mousedown', function (e) { e.stopPropagation(); send('p:'); });
    var active = null, records = {}, list, clamp, scr, header;
    syncPage = function () {
      var n = state.page;
      title.textContent = n.title; sub.textContent = n.sub;
      if (pv && n.preview) {
        if (pvImg.__src !== n.preview.img) { pvImg.__src = n.preview.img; if (n.preview.img) pvImg.src = n.preview.img; }
        pvImg.style.display = n.preview.img ? 'flex' : 'none';
        paintText(pvLabel, n.preview.l, 'pg-pv-l', n.preview.c);
      }
      back.style.display = n.back ? 'flex' : 'none';
      n.tabs.forEach(function (t, i) {
        if (tabs[i]) tabs[i].classList.toggle('sel', t.id === n.tab);
        if (t.id === n.tab) mark.style.transform = 'translateY(' + i * 5.2 + 'vh)';
      });
      if (active !== n.tab) {
        if (typing) leaveField();
        if (listening) stopListen(false);
        while (body.firstChild) body.removeChild(body.firstChild);
        active = n.tab; records = {};
        header = el('b-h'); body.appendChild(header);
        scr = el('scr b-list'); list = el('scr-i pg-list'); scr.appendChild(list); body.appendChild(scr);
        clamp = scroller(scr, list, 'page:' + n.id + ':' + active);
      }
      n.tabs.forEach(function (t) { if (t.id === active) header.textContent = t.l; });
      var next = {};
      n.rows.forEach(function (r, i) {
        var key = '$' + r.key, record = records[key];
        if (record && record.shape !== pageShape(r)) {
          if (typing && record.node.contains(typing)) leaveField();
          if (listening && record.node.contains(listening.btn)) stopListen(false);
          list.removeChild(record.node); record = null;
        }
        if (!record) record = pageRow(r); else record.update(r);
        next[key] = record;
        if (list.children[i] !== record.node) list.insertBefore(record.node, list.children[i] || null);
      });
      Object.keys(records).forEach(function (key) {
        if (!next[key] && records[key].node.parentNode === list) {
          if (typing && records[key].node.contains(typing)) leaveField();
          if (listening && records[key].node.contains(listening.btn)) stopListen(false);
          list.removeChild(records[key].node);
        }
      });
      records = next;
      requestAnimationFrame(function () { requestAnimationFrame(clamp); });
    };
    win.appendChild(side); win.appendChild(body); gui.appendChild(win);
    syncPage();
  }
)JS"
R"JS(

  function build() {
    while (gui.firstChild) gui.removeChild(gui.firstChild);
    syncRows = {}; syncMods = {}; syncPage = null;
    if (state.page) buildPage(); else if (state.layout === 0) buildPanels(); else buildWindow();
    applyValues();
  }

  function shape(s) {
    if (s.page) return 'page:' + s.page.id + JSON.stringify(s.page.tabs);
    function it(x) { return x.id + x.k + x.l + (x.cs ? x.cs.length + (x.sl ? 's' : '') : '') + (x.items ? '[' + x.items.map(it).join() + ']' : ''); }
    return s.layout + s.cats.map(function (c) {
      return c.name + c.t + c.mods.map(function (m) { return m.id + m.name + m.t + m.tid + m.items.map(it).join(); }).join();
    }).join();
  }

)JS"
R"JS(
  function liveCss(acc, pan, op) {
    var hov = mix(acc, '#ffffff', 0.18), under = mix(pan, '#000000', 0.3);
    return [
      '.a-col,#b-win{background-color:' + rgba(pan, op) + ';}',
      '#b-side{background-color:' + rgba(under, 0.5) + ';}',
      '.i-sec{color:' + acc + ';}',
      '.on>.sw,.sw.on{background-color:' + acc + ';}',
      '.btn:hover{background-color:' + rgba(acc, 0.6) + ';}',
      '.btn.listen{background-color:' + acc + ';}',
      '.seg .btn.sel{background-color:' + acc + ';}',
      '.sl-f{background-color:' + acc + ';}',
      '.txt:focus{border-color:' + acc + ';}',
      '.a-head{background-color:' + acc + ';}',
      '.a-mod.on{background-color:' + rgba(acc, 0.5) + ';}',
      '.a-mod.on:hover{background-color:' + rgba(hov, 0.7) + ';}',
      '#b-mark{background-color:' + acc + ';}',
      '.pg-hdr{color:' + acc + ';}',
      '.pg-btns>.btn.sel,.pg-sw>.btn.sel{background-color:' + acc + ';}',
    ].join('');
  }

)JS"
R"JS(
  function hslHex(h, s, l) {
    var c = (1 - Math.abs(2 * l - 1)) * s, x = c * (1 - Math.abs((h / 60) % 2 - 1)), m = l - c / 2;
    var r = h < 60 ? [c, x, 0] : h < 120 ? [x, c, 0] : h < 180 ? [0, c, x] : h < 240 ? [0, x, c] : h < 300 ? [x, 0, c] : [c, 0, x];
    var o = '#';
    for (var i = 0; i < 3; i++) {
      var v = Math.round((r[i] + m) * 255).toString(16);
      o += v.length < 2 ? '0' + v : v;
    }
    return o;
  }
)JS"
R"JS(
  function liveTheme() {
    var t = state.theme, op = t.opacity / 100;
    if (!t.rainbow) return liveCss(t.accent, t.panel, op);
    var cycle = 24000 / Math.max(1, t.rainbowSpeed || 4), hue = (Date.now() % cycle) / cycle * 360;
    return liveCss(hslHex(hue, 0.7, 0.6), hslHex(hue, 0.45, 0.16), op);
  }
  var rainbowRunning = false, rainbowAt = 0;
  function rainbowTick() {
    if (closing || restored || !state.theme.rainbow) { rainbowRunning = false; return; }
    var now = Date.now();
)JS"
R"JS(
    if (now - rainbowAt >= 40) { rainbowAt = now; accStyle.textContent = liveTheme(); }
    requestAnimationFrame(rainbowTick);
  }

  function applyValues() {
    if (state.page) { if (syncPage) syncPage(); return; }
    state.cats.forEach(function (c) {
      var pre = c.name === 'Favorites' ? 'f' : '';
      function it(x) { if (syncRows[pre + x.id]) syncRows[pre + x.id](x); if (x.items) x.items.forEach(it); }
      c.mods.forEach(function (m) { if (syncMods[pre + m.id]) syncMods[pre + m.id](m); m.items.forEach(it); });
    });
  }

  function applyTheme() {
    style.textContent = css(state.theme);
    accStyle.textContent = liveTheme();
    if (state.theme.rainbow && !rainbowRunning) { rainbowRunning = true; requestAnimationFrame(rainbowTick); }
  }

  window.__tkGuiUpdate = function (s) {
    var themeChanged = JSON.stringify(s.theme) !== JSON.stringify(state.theme);
    var was = shape(state), layoutChanged = s.layout !== state.layout ||
      !!s.page !== !!state.page || (s.page && state.page && s.page.id !== state.page.id);
    state = s;
    if (themeChanged) applyTheme();
    if (layoutChanged) {
      gui.classList.remove('in');
      setTimeout(function () {
        build();
        requestAnimationFrame(function () { requestAnimationFrame(function () { gui.classList.add('in'); }); });
      }, 130);
      return;
    }
    try {
      if (shape(s) !== was) { build(); return; }
      applyValues();
    } catch (e) { send('l:' + enc('update failed: ' + e)); }
  };

  function startListen(btn, it) {
    if (listening) listening.btn.classList.remove('listen');
    listening = { btn: btn, it: it, keys: [], held: 0 };
    btn.classList.add('listen');
    btn.textContent = '...';
  }
  function stopListen(save) {
    var l = listening;
    listening = null;
    l.btn.classList.remove('listen');
    l.btn.textContent = l.it.v || T('none', 'None');
    if (save) send('k:' + l.it.id + ':' + l.keys.join(','));
  }

  function close() {
    if (closing) return;
    closing = true;
    gui.classList.add('closing');
    gui.classList.remove('in');
    setTimeout(function () {
      document.removeEventListener('keydown', onKey, true);
      document.removeEventListener('keyup', onKeyUp, true);
      gui.remove();
)JS"
R"JS(
      requestAnimationFrame(function () { if (!restored) send('close'); });
    }, 50);
  }
  window.__tkGuiClose = close;
)JS"
R"JS(
  window.__tkGuiKeyClose = function () { if (!typing && !listening) close(); };
)JS"
R"JS(
  function onSubmitted() { if (typing && typing.__tkEnter) typing.__tkEnter(); }
  function onDismissed() { if (typing) leaveField(); }
  try { E.on('core:keyboard:submitted', onSubmitted); E.on('core:keyboard:dismissed', onDismissed); } catch (e) { send('l:' + enc('keyboard events: ' + e)); }
)JS"
R"JS(
  window.__tkGuiRestore = function (held) {
    closing = true;
    restored = true;
    document.removeEventListener('keydown', onKey, true);
    document.removeEventListener('keyup', onKeyUp, true);
    document.removeEventListener('mousedown', onMouseDown, true);
    try { E.off('core:keyboard:submitted', onSubmitted); E.off('core:keyboard:dismissed', onDismissed); } catch (e) {}
    gui.remove();
    if (style.parentNode) style.parentNode.removeChild(style);
    if (accStyle.parentNode) accStyle.parentNode.removeChild(accStyle);
    window.__tkGuiUpdate = null;
    window.__tkGuiDone = false;
    if (!held) return;
    try {
      var bundle = document.createElement('script');
      bundle.src = document.querySelector('script[src*="/hbui/index-"]').getAttribute('src');
      document.head.appendChild(bundle);
    } catch (e) { send('l:' + enc('restore failed: ' + e)); }
  };

  function onKey(e) {
    if (e.keyCode === 27 && !typing && !listening && Date.now() - leftAt < 300) {
      e.preventDefault();
      e.stopImmediatePropagation();
      return;
    }
    if (typing && !listening) {
      if (e.keyCode === 27) {
        leaveField();
        e.preventDefault();
        e.stopImmediatePropagation();
      }
      return;
    }
    e.preventDefault();
    e.stopImmediatePropagation();
    if (listening) {
      if (e.repeat) return;
      if (e.keyCode === 27) { listening.keys = []; stopListen(true); return; }
      if (listening.keys.indexOf(e.keyCode) < 0) { listening.keys.push(e.keyCode); listening.held++; }
      return;
    }
    if (e.keyCode === 27) { if (state.page && state.page.back) send('p:'); else close(); return; }
    if (e.keyCode === 9 && !e.repeat && !state.page) send('L:' + (state.layout === 0 ? 1 : 0));
  }
  function leaveField() {
    var field = typing;
    field.__tkCommit();
    typing = null;
    field.blur();
    var parent = field.parentNode, next = field.nextSibling;
    if (parent) { parent.removeChild(field); parent.insertBefore(field, next); }
  }
  function onKeyUp(e) {
    if (!listening) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    if (listening.keys.length && --listening.held <= 0) stopListen(true);
  }

  style = document.createElement('style');
  style.id = 'tk-gui-style';
  document.head.appendChild(style);
  accStyle = document.createElement('style');
  accStyle.id = 'tk-gui-accent';
  document.head.appendChild(accStyle);
  applyTheme();
)JS"
R"JS(
  gui = el('in'); gui.id = 'tk-gui';
)JS"
R"JS(
  var loc = window.__tkGuiLocale || '';
  var jp = 'Noto Sans JP', tc = 'Noto Sans TC', sc = 'Noto Sans SC', kr = 'Noto Sans KR', ar = 'Noto Sans AR', latin = 'Noto Sans';
  var order = loc.indexOf('ja') === 0 ? [jp, tc, sc, kr, latin] : loc === 'zh_TW' ? [tc, sc, jp, kr, latin] :
    loc === 'zh_CN' ? [sc, tc, jp, kr, latin] : loc.indexOf('ko') === 0 ? [kr, tc, sc, jp, latin] :
    loc.indexOf('ar_') === 0 ? [ar, latin, kr, tc, sc, jp] : [latin, sc, tc, jp, kr, ar];
  gui.style.setProperty('--localeSpecificNotoSansFonts',
    order.concat(['Noto Sans Mongolian', 'Noto Sans Syriac', 'Noto Sans TamilSupplement']).join(','));
)JS"
R"JS(  if (!document.body) {
    var body = document.createElement('body'), rootDiv = document.createElement('div');
    rootDiv.id = 'root';
    body.appendChild(rootDiv);
    document.documentElement.appendChild(body);
  }
  document.body.appendChild(gui);
  try { build(); } catch (e) { send('l:' + enc('build failed: ' + e)); }
  document.addEventListener('keydown', onKey, true);
  document.addEventListener('keyup', onKeyUp, true);
  function onMouseDown(e) {
    if (typing && e.target !== typing) leaveField();
  }
  document.addEventListener('mousedown', onMouseDown, true);
})();
)JS"
