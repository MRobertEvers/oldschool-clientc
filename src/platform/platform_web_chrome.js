/*
 * The browser's executor of the chrome protocol (docs/CHROME_PROTOCOL.md), the
 * page's side: an emscripten JS library (--js-library), so these ARE the C
 * symbols platform_web_chrome.c declares and no page has a script to load.
 *
 * A surface is a <canvas>. On a desk the rail and the page stand in the slot
 * beside the game (#plugin-chrome-mount), whose width C asks for; on a touch
 * device they lie over the game.
 *
 * Nothing is asked per frame: what happens is written into C's own memory
 * (struct WebChrome) as it happens, and C reads that.
 */
mergeInto(LibraryManager.library, {
  $TORIRS_CHROME__deps: ['$UTF8ToString'],
  $TORIRS_CHROME: {
    /* struct WebChrome, in words. */
    FACTS_NEW: 0, COUNT: 1, FACTS: 2, QUEUE: 14, QUEUE_MAX: 64, ENTRY: 12,
    /* struct ToriRSChromeSurfaceWant, in words. */
    WANT: 23,
    RAIL: 0, PAGE: 1, HANDLE: 2,
    MSG_OPENED: 2, MSG_RESIZED: 3, MSG_REFUSED: 5, MSG_INPUT: 6,
    MOVE: 1, DOWN: 2, UP: 3, CANCEL: 4, LEAVE: 5, SCROLL: 6,

    at: 0,

    start: function (ptr) {
      const self = this;
      const device = globalThis.torirsMobileDevice;
      this.at = ptr >> 2;
      this.touch = !!(device && device.mobile);
      this.surfaces = new Map();
      this.images = new Map();
      this.faces = new Map();
      this.colours = new Map();
      this.dpr = 0;
      this.origin = { left: 0, top: 0 };
      this.windowW = 0;
      this.drawer = false;
      this.app = document.getElementById('torirs-app') || document.body;
      if (this.touch) {
        this.host = document.createElement('div');
        this.host.style.cssText = 'position:fixed;left:0;top:0;width:0;height:0;z-index:15';
        this.app.appendChild(this.host);
        document.documentElement.classList.add('torirs-plugin-tab');
      } else {
        this.host = document.getElementById('plugin-chrome-mount') || document.createElement('aside');
        if (!this.host.parentNode) {
          this.host.style.cssText = 'position:fixed;right:0;top:0;bottom:0';
          this.app.appendChild(this.host);
        } else {
          this.host.style.position = 'relative';
        }
      }
      this.look_ = () => { self.look(); };
      this.later_ = () => { self.look(); setTimeout(self.look_, 350); };
      this.canvas_ = () => { self.watch(); self.look(); };
      window.addEventListener('resize', this.look_);
      window.addEventListener('orientationchange', this.later_);
      window.addEventListener('torirs-canvas-replaced', this.canvas_);
      if (this.touch && globalThis.visualViewport) {
        visualViewport.addEventListener('resize', this.look_);
        document.addEventListener('focusout', this.later_);
      }
      if (typeof ResizeObserver === 'function') { this.sizes = new ResizeObserver(this.look_); }
      this.watch();
      this.look();
    },

    watch: function () {
      if (!this.sizes) { return; }
      this.sizes.disconnect();
      this.sizes.observe(Module.canvas);
      if (!this.touch) { this.sizes.observe(this.host); }
    },

    stop: function () {
      for (const s of this.surfaces.values()) { s.el.remove(); }
      this.surfaces.clear();
      this.images.clear();
      for (const f of this.faces.values()) { document.fonts.delete(f.face); }
      if (this.sizes) { this.sizes.disconnect(); }
      window.removeEventListener('resize', this.look_);
      window.removeEventListener('orientationchange', this.later_);
      window.removeEventListener('torirs-canvas-replaced', this.canvas_);
      if (this.touch && globalThis.visualViewport) {
        visualViewport.removeEventListener('resize', this.look_);
        document.removeEventListener('focusout', this.later_);
      }
      if (this.touch) {
        this.host.remove();
        document.documentElement.classList.remove('torirs-plugin-tab');
      } else { this.strip(0, 0); }
      this.at = 0;
    },

    /* Which side a notch is on. An iPhone keeps a margin on both sides and
     * says nothing of which is needed; its orientation does. A device with one
     * margin has said it. */
    cutout: function (left, right) {
      if (!left && !right) { return 0; }
      if (!left || !right) { return left ? 1 : 2; }
      if (window.orientation === 90) { return 1; }
      if (window.orientation === -90) { return 2; }
      return 4;
    },

    keyboard: function (box) {
      const vv = globalThis.visualViewport;
      const a = document.activeElement;
      if (!this.touch || !vv || !a || (a.tagName !== 'INPUT' && a.tagName !== 'TEXTAREA')) { return 0; }
      const covered = box.bottom - (vv.offsetTop + vv.height);
      /* A browser bar settling is a few points; a keyboard never is. */
      return covered < 40 ? 0 : covered;
    },

    /* What the platform is, said whole when any of it has changed. */
    look: function () {
      if (!this.at) { return; }
      const box = Module.canvas.getBoundingClientRect();
      const strip = this.touch ? 0 : this.host.clientWidth;
      const height = strip ? this.host.clientHeight : box.height;
      const dpr = window.devicePixelRatio || 1;
      const safe = (this.touch && globalThis.torirsSafeArea) || [0, 0, 0, 0];
      if (box.width <= 0 || height <= 0) { return; }
      const px = v => Math.round(v * dpr);
      const facts = [px(box.width + strip), px(height), Math.round(dpr * 1000),
        px(safe[0]), px(safe[1]), px(safe[2]), px(safe[3]), this.cutout(safe[0], safe[2]),
        px(this.keyboard(box)), this.touch ? 1 : 0, 1,
        1 << this.RAIL | 1 << this.PAGE | (this.touch ? 1 << this.HANDLE : 0)];
      let moved = false;
      for (let i = 0; i < facts.length; i++) {
        if (HEAP32[this.at + this.FACTS + i] !== facts[i]) {
          HEAP32[this.at + this.FACTS + i] = facts[i];
          moved = true;
        }
      }
      this.origin = { left: box.left, top: box.top };
      if (this.touch) {
        this.host.style.left = box.left + 'px';
        this.host.style.top = box.top + 'px';
      }
      if (this.windowW !== facts[0] || this.dpr !== dpr) {
        this.windowW = facts[0];
        this.dpr = dpr;
        for (const s of this.surfaces.values()) { this.place(s); }
      }
      if (moved) { HEAP32[this.at + this.FACTS_NEW] = 1; }
    },

    say: function (message, id, kind, e, w, h, amount) {
      const at = this.at;
      let n = HEAP32[at + this.COUNT];
      let last = n > 0 ? at + this.QUEUE + (n - 1) * this.ENTRY : -1;
      /* A pointer moves more often than a frame is drawn: only where it is
       * now matters. */
      const again = last >= 0 && message === this.MSG_INPUT && kind === this.MOVE &&
        HEAP32[last] === message && HEAP32[last + 1] === kind && HEAP32[last + 2] === id;
      if (!again) {
        /* Full means the client has not asked for a long time (it is loading).
         * A press that loses its release is ended by the link. */
        if (n === this.QUEUE_MAX) { return; }
        last = at + this.QUEUE + n * this.ENTRY;
        HEAP32[at + this.COUNT] = n + 1;
      }
      const dpr = this.dpr;
      HEAP32[last] = message;
      HEAP32[last + 1] = kind;
      HEAP32[last + 2] = id;
      HEAP32[last + 3] = e ? Math.floor(e.offsetX * dpr) : -1;
      HEAP32[last + 4] = e ? Math.floor(e.offsetY * dpr) : -1;
      HEAP32[last + 5] = e ? Math.floor((e.clientX - this.origin.left) * dpr) : -1;
      HEAP32[last + 6] = e ? Math.floor((e.clientY - this.origin.top) * dpr) : -1;
      HEAP32[last + 7] = w;
      HEAP32[last + 8] = h;
      HEAP32[last + 9] = e && e.button === 2 ? 1 : 0;
      HEAP32[last + 10] = amount;
      HEAP32[last + 11] = e ? e.timeStamp | 0 : 0;
    },

    /* The width beside the game, in CSS pixels: the page's own slot. */
    strip: function (rail, page) {
      const width = rail + page;
      this.host.hidden = width === 0;
      this.host.style.width = width + 'px';
      this.host.style.flex = '0 0 ' + width + 'px';
      document.documentElement.style.setProperty('--torirs-dock-width', width + 'px');
      /* SDL reads the canvas's box on a window resize only. */
      window.dispatchEvent(new Event('resize'));
    },

    place: function (s) {
      const css = v => v / this.dpr + 'px';
      const st = s.el.style;
      if (this.touch) { st.left = css(s.x); } else { st.right = css(this.windowW - s.x - s.w); }
      st.top = css(s.y);
      st.width = css(s.w);
      st.height = css(s.h);
    },

    open: function (id, role, title) {
      const self = this;
      const el = document.createElement('canvas');
      const s = { id, role, el, x: 0, y: 0, w: 0, h: 0, words: null, pointer: null,
        ctx: el.getContext('2d', { alpha: role === this.HANDLE }) };
      el.style.cssText = 'position:absolute;touch-action:none;user-select:none;' +
        '-webkit-user-select:none;-webkit-touch-callout:none;-webkit-tap-highlight-color:transparent';
      el.setAttribute('role', 'img');
      el.setAttribute('aria-label', title);
      /* torirs_pagecore.js: a tap here may lead to typing, as one on the
       * game's canvas does. */
      el.dataset.torirsKeys = '1';
      /* For tools/web/web_chrome_check.mjs: what a surface shows. */
      el.torirsSurface = s;
      const input = (kind, e, amount) => { self.say(self.MSG_INPUT, id, kind, e, 0, 0, amount || 0); };
      el.addEventListener('pointerdown', e => {
        e.preventDefault();
        if (s.pointer !== null) { return; }
        s.pointer = e.pointerId;
        /* Refused when the finger is already gone; its lift still comes. */
        try { el.setPointerCapture(e.pointerId); } catch (err) { /* */ }
        input(self.DOWN, e);
      });
      el.addEventListener('pointermove', e => {
        if (s.pointer === null ? e.pointerType !== 'touch' : s.pointer === e.pointerId) { input(self.MOVE, e); }
      });
      el.addEventListener('pointerup', e => {
        if (s.pointer !== e.pointerId) { return; }
        s.pointer = null;
        input(self.UP, e);
      });
      el.addEventListener('pointercancel', e => {
        if (s.pointer !== e.pointerId) { return; }
        s.pointer = null;
        input(self.CANCEL, null);
      });
      el.addEventListener('pointerleave', () => { if (s.pointer === null) { input(self.LEAVE, null); } });
      el.addEventListener('wheel', e => {
        e.preventDefault();
        const unit = e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? el.clientHeight : 1;
        const amount = Math.round(e.deltaY * unit * self.dpr);
        if (amount) { input(self.SCROLL, e, amount); }
      }, { passive: false });
      /* The game listens on the document, and must not hear these; and a
       * touch must not become a click that takes the keyboard's focus. */
      for (const type of ['mousedown', 'mouseup', 'mousemove', 'click', 'contextmenu', 'touchstart',
        'touchmove', 'touchend', 'touchcancel']) {
        el.addEventListener(type, e => { e.stopPropagation(); e.preventDefault(); }, { passive: false });
      }
      this.host.appendChild(el);
      this.surfaces.set(id, s);
      return s;
    },

    wants: function (ptr, count) {
      const wanted = new Set();
      let page = null;
      for (let i = 0; i < count; i++) { wanted.add(HEAP32[(ptr >> 2) + i * this.WANT]); }
      for (const s of [...this.surfaces.values()]) {
        if (wanted.has(s.id)) { continue; }
        s.el.remove();
        this.surfaces.delete(s.id);
      }
      for (let i = 0; i < count; i++) {
        const at = (ptr >> 2) + i * this.WANT;
        const [id, role, x, y, w, h, z] = HEAP32.subarray(at, at + 7);
        let s = this.surfaces.get(id);
        const fresh = !s;
        if (fresh) {
          if (w <= 0 || h <= 0 || !(HEAP32[this.at + this.FACTS + 11] & 1 << role)) {
            this.say(this.MSG_REFUSED, id, 0, null, 0, 0, 0);
            continue;
          }
          s = this.open(id, role, UTF8ToString((at + 7) << 2));
        }
        if (role === this.PAGE) { page = s; }
        const resized = s.w !== w || s.h !== h;
        if (!resized && s.x === x && s.y === y) { continue; }
        s.x = x; s.y = y; s.w = w; s.h = h;
        s.el.style.zIndex = z;
        this.place(s);
        if (resized) { this.say(fresh ? this.MSG_OPENED : this.MSG_RESIZED, id, 0, null, w, h, 0); }
      }
      if (this.touch) { this.drawerFor(page); }
    },

    /* The page's own view controls come and go with the plugin page, clear of
     * it when it is on their side. */
    drawerFor: function (page) {
      const right = page && page.x * 2 > this.windowW ? (this.windowW - page.x) / this.dpr : 0;
      document.documentElement.style.setProperty('--torirs-drawer-width', right + 'px');
      if (this.drawer === !!page) { return; }
      this.drawer = !!page;
      if (typeof globalThis.torirsPageDrawer === 'function') { globalThis.torirsPageDrawer(this.drawer); }
    },

    /* ---- painting ------------------------------------------------------- */

    colour: function (argb) {
      let c = this.colours.get(argb);
      if (!c) {
        c = 'rgba(' + (argb >>> 16 & 255) + ',' + (argb >>> 8 & 255) + ',' + (argb & 255) + ',' +
          (argb >>> 24) / 255 + ')';
        this.colours.set(argb, c);
      }
      return c;
    },

    round: function (ctx, x, y, w, h, r) {
      r = Math.min(r, w / 2, h / 2);
      ctx.beginPath();
      if (r <= 0) { ctx.rect(x, y, w, h); return; }
      ctx.moveTo(x + r, y);
      ctx.arcTo(x + w, y, x + w, y + h, r);
      ctx.arcTo(x + w, y + h, x, y + h, r);
      ctx.arcTo(x, y + h, x, y, r);
      ctx.arcTo(x, y, x + w, y, r);
      ctx.closePath();
    },

    paint: function (s) {
      const ctx = s.ctx;
      const a = s.words;
      let font = '';
      if (!a) { return; }
      ctx.save();
      if (s.role === this.HANDLE) { ctx.clearRect(0, 0, s.el.width, s.el.height); }
      for (let i = 0; i < a.length;) {
        const op = a[i] & 255;
        const end = i + 1 + (a[i] >>> 8);
        const x = a[i + 1], y = a[i + 2], w = a[i + 3], h = a[i + 4];
        if (op === 1) {
          ctx.restore();
          ctx.save();
          font = '';
          ctx.beginPath();
          ctx.rect(x, y, Math.max(w, 0), Math.max(h, 0));
          ctx.clip();
        } else if (op === 2 && w > 0 && h > 0) {
          ctx.fillStyle = this.colour(a[i + 6]);
          if (a[i + 5] <= 0) { ctx.fillRect(x, y, w, h); } else {
            this.round(ctx, x, y, w, h, a[i + 5]);
            ctx.fill();
          }
        } else if (op === 3 && w > a[i + 6] && h > a[i + 6]) {
          const half = a[i + 6] / 2;
          ctx.strokeStyle = this.colour(a[i + 7]);
          ctx.lineWidth = a[i + 6];
          this.round(ctx, x + half, y + half, w - 2 * half, h - 2 * half, a[i + 5] - half);
          ctx.stroke();
        } else if (op === 4) {
          ctx.strokeStyle = this.colour(a[i + 6]);
          ctx.lineWidth = a[i + 5];
          ctx.beginPath();
          ctx.moveTo(x, y);
          ctx.lineTo(w, h);
          ctx.stroke();
        } else if (op === 5) {
          /* A face that is still being read: painted again when it is. */
          const face = this.faces.get(a[i + 1]);
          if (face && face.ready) {
            const now = a[i + 2] / 64 + 'px ' + face.name;
            if (now !== font) { ctx.font = font = now; }
            ctx.fillStyle = this.colour(a[i + 5]);
            for (let g = i + 6; g < end; g++) {
              const c = a[g] & 255;
              if (c !== 32) { ctx.fillText(String.fromCharCode(c), a[i + 3] + (a[g] >> 8), a[i + 4]); }
            }
          }
        } else if (op === 6) {
          const image = this.images.get(a[i + 5]);
          if (image && w > 0 && h > 0) {
            ctx.imageSmoothingEnabled = false;
            ctx.globalAlpha = a[i + 6] / 255;
            ctx.drawImage(image, x, y, w, h);
            ctx.globalAlpha = 1;
          }
        }
        i = end;
      }
      ctx.restore();
    },

    picture: function (id, w, h, ptr, count) {
      const s = this.surfaces.get(id);
      if (!s) { return; }
      s.words = HEAP32.slice(ptr >> 2, (ptr >> 2) + count);
      if (s.el.width !== w || s.el.height !== h) {
        s.el.width = w;
        s.el.height = h;
      }
      this.paint(s);
    },

    image: function (id, w, h, ptr) {
      const el = document.createElement('canvas');
      const ctx = el.getContext('2d');
      const data = ctx.createImageData(w, h);
      const out = data.data;
      el.width = w;
      el.height = h;
      for (let i = 0; i < w * h; i++) {
        const v = HEAP32[(ptr >> 2) + i];
        /* The array clamps: 0x1FF would be 255, not 0xFF. */
        out[i * 4] = v >>> 16 & 255;
        out[i * 4 + 1] = v >>> 8 & 255;
        out[i * 4 + 2] = v & 255;
        out[i * 4 + 3] = v >>> 24;
      }
      ctx.putImageData(data, 0, 0);
      this.images.set(id, el);
      for (const s of this.surfaces.values()) { this.paint(s); }
    },

    face: function (slot, ptr, size) {
      const name = 'torirs-chrome-' + slot;
      const entry = { name, ready: false, face: new FontFace(name, HEAPU8.slice(ptr, ptr + size)) };
      this.faces.set(slot, entry);
      document.fonts.add(entry.face);
      entry.face.load().then(() => {
        entry.ready = true;
        if (!this.at) { return; }
        for (const s of this.surfaces.values()) { this.paint(s); }
      }, err => { console.error('[torirs] chrome: face ' + slot + ' was not read', err); });
    },
  },

  web_chrome_start__deps: ['$TORIRS_CHROME'],
  web_chrome_start: function (state) { TORIRS_CHROME.start(state); },
  web_chrome_stop__deps: ['$TORIRS_CHROME'],
  web_chrome_stop: function () { TORIRS_CHROME.stop(); },
  web_chrome_strip__deps: ['$TORIRS_CHROME'],
  web_chrome_strip: function (rail, page) { TORIRS_CHROME.strip(rail, page); },
  web_chrome_surfaces__deps: ['$TORIRS_CHROME'],
  web_chrome_surfaces: function (wants, count) { TORIRS_CHROME.wants(wants, count); },
  web_chrome_picture__deps: ['$TORIRS_CHROME'],
  web_chrome_picture: function (id, w, h, words, count) { TORIRS_CHROME.picture(id, w, h, words, count); },
  web_chrome_image__deps: ['$TORIRS_CHROME'],
  web_chrome_image: function (id, w, h, argb) { TORIRS_CHROME.image(id, w, h, argb); },
  web_chrome_face__deps: ['$TORIRS_CHROME'],
  web_chrome_face: function (slot, ttf, size) { TORIRS_CHROME.face(slot, ttf, size); },
  web_chrome_open_url__deps: ['$UTF8ToString'],
  web_chrome_open_url: function (url) {
    const text = UTF8ToString(url);
    return text.startsWith('https://') && window.open(text, '_blank', 'noopener') !== undefined ? 1 : 0;
  },
});
