(() => {
  "use strict";

  const $ = (sel, root = document) => root.querySelector(sel);
  const $$ = (sel, root = document) => Array.from(root.querySelectorAll(sel));
  const reducedMotion = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  const hasSerial = typeof navigator !== "undefined" && Boolean(navigator.serial && typeof navigator.serial.requestPort === "function");

  /* Toasts */
  const toastStack = $("#toastStack");
  function showToast(msg, kind = "ok", ms = 3200) {
    if (!toastStack) return;
    const el = document.createElement("div");
    el.className = "toast " + kind;
    el.textContent = msg;
    toastStack.appendChild(el);
    window.setTimeout(() => {
      el.remove();
    }, ms);
  }

  /* Mobile nav dropdown */
  const navToggle = $("#navToggle");
  const navDropdown = $("#navDropdown");
  if (navToggle && navDropdown) {
    navToggle.addEventListener("click", () => {
      const open = navToggle.getAttribute("aria-expanded") === "true";
      navToggle.setAttribute("aria-expanded", String(!open));
      navDropdown.hidden = open;
    });
    $$("a", navDropdown).forEach((link) => {
      link.addEventListener("click", () => {
        navToggle.setAttribute("aria-expanded", "false");
        navDropdown.hidden = true;
      });
    });
    document.addEventListener("keydown", (ev) => {
      if (ev.key === "Escape" && !navDropdown.hidden) {
        navToggle.setAttribute("aria-expanded", "false");
        navDropdown.hidden = true;
      }
    });
  }

  /* Copy buttons on code blocks */
  $$("[data-copy]").forEach((btn) => {
    const label = $("span", btn);
    const defaultText = label ? label.textContent : "Copy";
    btn.addEventListener("click", async () => {
      const card = btn.closest(".code-card");
      const code = card ? $("pre code", card) : null;
      if (!code) return;
      const text = code.textContent || "";
      try {
        await navigator.clipboard.writeText(text);
      } catch (_) {
        const ta = document.createElement("textarea");
        ta.value = text;
        ta.setAttribute("readonly", "");
        ta.style.position = "fixed";
        ta.style.opacity = "0";
        document.body.appendChild(ta);
        ta.select();
        document.execCommand("copy");
        ta.remove();
      }
      btn.classList.add("copied");
      if (label) label.textContent = "✓ copied";
      showToast("Copied command to clipboard", "ok", 2000);
      window.setTimeout(() => {
        btn.classList.remove("copied");
        if (label) label.textContent = defaultText;
      }, 1700);
    });
  });

  /* Platform DNS tabs */
  $$("[data-tabs]").forEach((group) => {
    const tabs = $$('[role="tab"]', group);
    const panels = $$('[role="tabpanel"]', group);
    tabs.forEach((tab) => {
      tab.addEventListener("click", () => {
        const targetId = tab.getAttribute("aria-controls");
        tabs.forEach((t) => {
          const active = t === tab;
          t.classList.toggle("active", active);
          t.setAttribute("aria-selected", String(active));
        });
        panels.forEach((panel) => {
          panel.hidden = panel.id !== targetId;
        });
      });
    });
  });

  /* Scroll reveals + Liquid Glass nav pill + rAF-coalesced scrollspy and hero parallax */
  const sections = $$("main section.sec[id]");
  const navBar = $("#top");
  const navLinksWrap = $(".nav-links");
  const navPill = $("#navPill");
  const navLinks = $$(".nav-links a[href^='#']");
  const heroParallax = $("#heroParallax");

  if ("IntersectionObserver" in window) {
    const revealObs = new IntersectionObserver((entries) => {
      for (let i = 0; i < entries.length; i += 1) {
        const entry = entries[i];
        if (entry.isIntersecting) {
          entry.target.classList.add("is-visible");
          revealObs.unobserve(entry.target);
        }
      }
    }, { threshold: 0.06 });
    sections.forEach((sec) => {
      if (reducedMotion) sec.classList.add("is-visible");
      else revealObs.observe(sec);
    });
  } else {
    sections.forEach((sec) => sec.classList.add("is-visible"));
  }

  /* Subtle pointer-tracked specular sheen on top bar (rAF-coalesced, zero layout work) */
  if (navBar && !reducedMotion) {
    let sheenRaf = 0;
    let pendingMx = 50;
    navBar.addEventListener("pointermove", (ev) => {
      const rect = navBar.getBoundingClientRect();
      if (rect.width > 0) {
        pendingMx = Math.max(0, Math.min(100, ((ev.clientX - rect.left) / rect.width) * 100));
        if (!sheenRaf) {
          sheenRaf = window.requestAnimationFrame(() => {
            sheenRaf = 0;
            navBar.style.setProperty("--mx", pendingMx.toFixed(1) + "%");
          });
        }
      }
    }, { passive: true });
  }

  function positionNavPill(linkEl) {
    if (!navPill || !navLinksWrap || !linkEl) return;
    if (navLinksWrap.offsetParent === null) return;
    navPill.style.width = linkEl.offsetWidth + "px";
    navPill.style.transform = "translate3d(" + linkEl.offsetLeft + "px, 0, 0)";
    navPill.classList.add("is-ready");
  }

  const navHrefSet = new Set(navLinks.map((a) => a.getAttribute("href")));
  let lastActiveNavHref = "";
  let lockedNavHref = "";
  let lockUntilTs = 0;
  let isScrolledState = false;

  function applyActiveLinks(navHref) {
    if (navHref !== lastActiveNavHref) {
      lastActiveNavHref = navHref;
      let activeEl = null;
      for (let i = 0; i < navLinks.length; i += 1) {
        const match = navLinks[i].getAttribute("href") === navHref;
        navLinks[i].classList.toggle("active", match);
        if (match) activeEl = navLinks[i];
      }
      if (activeEl) positionNavPill(activeEl);
    }
  }

  navLinks.forEach((link) => {
    link.addEventListener("click", () => {
      const targetHref = link.getAttribute("href") || "";
      lockedNavHref = targetHref;
      lockUntilTs = Date.now() + 900;
      applyActiveLinks(targetHref);
    });
  });

  if (navLinksWrap) {
    window.addEventListener("resize", () => {
      const activeEl = $(".nav-links a.active");
      if (activeEl) positionNavPill(activeEl);
    }, { passive: true });
  }

  let scrollTicking = false;
  function handleScrollFrame() {
    scrollTicking = false;
    const y = window.scrollY || 0;
    if (navBar) {
      const scrolled = y > 24;
      if (scrolled !== isScrolledState) {
        isScrolledState = scrolled;
        navBar.classList.toggle("is-scrolled", scrolled);
      }
    }
    if (heroParallax && !reducedMotion && y <= 600) {
      heroParallax.style.transform = "translate3d(0," + (y * 0.03).toFixed(1) + "px,0)";
    }
    const threshold = 136;
    let activeNavHref = navLinks[0] ? navLinks[0].getAttribute("href") : "";
    for (let i = 0; i < sections.length; i += 1) {
      const rect = sections[i].getBoundingClientRect();
      if (rect.top <= threshold) {
        const href = "#" + sections[i].id;
        if (navHrefSet.has(href)) activeNavHref = href;
      } else {
        break;
      }
    }
    if (lockedNavHref && Date.now() < lockUntilTs) {
      activeNavHref = lockedNavHref;
    } else {
      lockedNavHref = "";
    }
    applyActiveLinks(activeNavHref);
  }
  window.addEventListener("scroll", () => {
    if (!scrollTicking) {
      scrollTicking = true;
      window.requestAnimationFrame(handleScrollFrame);
    }
  }, { passive: true });
  handleScrollFrame();

  /* Hero typing line */
  const typingEl = $("#typingText");
  const phrases = [
    "flash over USB.",
    "configure over serial.",
    "watch ads die live.",
    "no terminal. no phone."
  ];
  if (typingEl && !reducedMotion) {
    let pIdx = 0;
    let cIdx = phrases[0].length;
    let deleting = true;
    const tickTyping = () => {
      const phrase = phrases[pIdx];
      if (deleting) {
        cIdx -= 1;
        typingEl.textContent = phrase.slice(0, cIdx);
        if (cIdx <= 0) {
          deleting = false;
          pIdx = (pIdx + 1) % phrases.length;
          window.setTimeout(tickTyping, 260);
          return;
        }
        window.setTimeout(tickTyping, 34);
      } else {
        cIdx += 1;
        typingEl.textContent = phrase.slice(0, cIdx);
        if (cIdx >= phrase.length) {
          deleting = true;
          window.setTimeout(tickTyping, 1550);
          return;
        }
        window.setTimeout(tickTyping, 58);
      }
    };
    window.setTimeout(tickTyping, 1500);
  }

  /* Live resolver simulation canvas with offscreen static cache + PC / Phone / Laptop devices */
  const canvas = $("#resolverCanvas");
  const simCard = $("#simCard");
  const simToggle = $("#simToggle");
  const simToggleLabel = $("#simToggleLabel");
  const simToggleIcon = $("#simToggleIcon use");
  const simSpeed = $("#simSpeed");
  const simBurst = $("#simBurst");
  const simBlockedEl = $("#simBlocked");
  const simForwardedEl = $("#simForwarded");
  const simRatioBar = $("#simRatioBar");

  const AD_DOMAINS = [
    "doubleclick.net",
    "adnxs.com",
    "taboola.com",
    "criteo.com",
    "pubmatic.com",
    "outbrain.com",
    "scorecardresearch.com",
    "pagead2.googlesyndication.com"
  ];
  const CLEAN_DOMAINS = [
    "example.com",
    "github.com",
    "wikipedia.org",
    "mozilla.org",
    "cloudflare.com",
    "debian.org",
    "kernel.org",
    "ietf.org"
  ];
  const LANE_NAMES = ["PC", "PHONE", "LAPTOP"];

  if (canvas && canvas.getContext) {
    const ctx = canvas.getContext("2d", { alpha: false, desynchronized: true });
    const bgCache = document.createElement("canvas");
    const bgCtx = bgCache.getContext ? bgCache.getContext("2d", { alpha: false }) : null;
    const pillCache = new Map();
    const hexSprites = { idle: null, hit: null };

    let width = 760;
    let height = 300;
    let dpr = 1;
    let paused = reducedMotion;
    let inView = true;
    let tabVisible = !document.hidden;
    let speed = 1;
    let blockedCount = 0;
    let forwardedCount = 0;
    let lastBlockedDom = -1;
    let lastForwardedDom = -1;
    let spawnTimer = 0;
    let lastTs = 0;
    let rafId = 0;
    let nodePulse = 0;
    const lanePulse = [0, 0, 0];
    const packets = [];
    const sparks = [];

    function syncCounters() {
      if (blockedCount !== lastBlockedDom) {
        lastBlockedDom = blockedCount;
        if (simBlockedEl) simBlockedEl.textContent = String(blockedCount);
      }
      if (forwardedCount !== lastForwardedDom) {
        lastForwardedDom = forwardedCount;
        if (simForwardedEl) simForwardedEl.textContent = String(forwardedCount);
      }
      const total = blockedCount + forwardedCount;
      const pct = total > 0 ? Math.round((blockedCount / total) * 100) : 45;
      if (simRatioBar) simRatioBar.style.width = pct + "%";
    }

    function syncToggleUi() {
      if (simToggleLabel) simToggleLabel.textContent = paused ? "Play" : "Pause";
      if (simToggleIcon) simToggleIcon.setAttribute("href", paused ? "#i-play" : "#i-pause");
    }
    syncToggleUi();

    function laneY(index) {
      const top = 66;
      const span = height - 122;
      return top + (span / 2) * index;
    }

    function layoutCoords() {
      const compact = width < 480;
      return {
        compact,
        devX: compact ? 42 : Math.max(66, width * 0.1),
        laneStartX: compact ? 66 : Math.max(96, width * 0.145),
        midX: width * 0.5,
        midY: laneY(1),
        rightX: compact ? width - 42 : Math.min(width - 62, width * 0.895)
      };
    }

    /* Pre-render each domain badge once so rAF never invokes fillText */
    function getPillSprite(domain, isAd) {
      const key = (isAd ? "A:" : "C:") + domain;
      let sprite = pillCache.get(key);
      if (sprite) return sprite;

      const c = document.createElement("canvas");
      const sctx = c.getContext ? c.getContext("2d") : null;
      if (!sctx) return null;

      const font = '600 10.5px ui-monospace, "SF Mono", Menlo, monospace';
      sctx.font = font;
      const w = Math.ceil(sctx.measureText(domain).width) + 12;
      const h = 16;
      c.width = Math.ceil(w * dpr);
      c.height = Math.ceil(h * dpr);
      sctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      sctx.fillStyle = "#060b09";
      sctx.fillRect(0, 0, w, h);
      sctx.strokeStyle = isAd ? "rgba(255, 77, 95, 0.65)" : "rgba(60, 224, 129, 0.58)";
      sctx.lineWidth = 1;
      sctx.strokeRect(0.5, 0.5, w - 1, h - 1);
      sctx.font = font;
      sctx.textAlign = "center";
      sctx.textBaseline = "middle";
      sctx.fillStyle = isAd ? "#ff9ca6" : "#8ff0b4";
      sctx.fillText(domain, w / 2, h / 2 + 0.5);

      sprite = { canvas: c, w, h };
      pillCache.set(key, sprite);
      return sprite;
    }

    /* Pre-render idle and pulsed ESP ADBLOCK center hexagon sprites */
    function buildHexSprites() {
      const baseR = Math.min(48, Math.max(36, width * 0.062));
      const box = Math.ceil((baseR + 10) * 2);
      ["idle", "hit"].forEach((mode) => {
        const c = document.createElement("canvas");
        const hctx = c.getContext ? c.getContext("2d") : null;
        if (!hctx) return;
        c.width = Math.ceil(box * dpr);
        c.height = Math.ceil(box * dpr);
        hctx.setTransform(dpr, 0, 0, dpr, 0, 0);
        const cx = box / 2;
        const cy = box / 2;
        const r = mode === "hit" ? baseR + 4 : baseR;
        hctx.beginPath();
        for (let i = 0; i < 6; i += 1) {
          const a = (Math.PI / 3) * i - Math.PI / 6;
          const px = cx + Math.cos(a) * r;
          const py = cy + Math.sin(a) * r;
          if (i === 0) hctx.moveTo(px, py);
          else hctx.lineTo(px, py);
        }
        hctx.closePath();
        hctx.fillStyle = "#102118";
        hctx.fill();
        hctx.lineWidth = 2.4;
        hctx.strokeStyle = mode === "hit" ? "#ff5fa8" : "#3ce081";
        hctx.stroke();

        hctx.textAlign = "center";
        hctx.textBaseline = "middle";
        hctx.font = '700 10.5px ui-monospace, "SF Mono", Menlo, monospace';
        hctx.fillStyle = "#e9f4ec";
        hctx.fillText("ESP", cx, cy - 6);
        hctx.fillStyle = "#8ff0b4";
        hctx.fillText("ADBLOCK", cx, cy + 8);
        hexSprites[mode] = { canvas: c, size: box };
      });
    }

    function drawDeviceIcon(target, kind, cx, cy, compact) {
      const s = compact ? 0.84 : 1;
      target.save();
      target.translate(cx, cy);
      target.scale(s, s);

      target.beginPath();
      target.arc(0, 0, 21, 0, Math.PI * 2);
      target.fillStyle = "#16281f";
      target.fill();
      target.lineWidth = 1.25;
      target.strokeStyle = "rgba(63, 198, 234, 0.48)";
      target.stroke();

      target.strokeStyle = "#e9f4ec";
      target.fillStyle = "rgba(63, 198, 234, 0.24)";
      target.lineWidth = 1.6;
      target.lineJoin = "round";
      target.lineCap = "round";

      if (kind === 0) {
        target.fillRect(-11, -9, 17, 12);
        target.strokeRect(-11, -9, 17, 12);
        target.beginPath();
        target.moveTo(-2.5, 3);
        target.lineTo(-2.5, 8);
        target.moveTo(-7, 8);
        target.lineTo(2, 8);
        target.stroke();
        target.strokeRect(8.5, -7, 4.5, 15);
      } else if (kind === 1) {
        target.beginPath();
        if (target.roundRect) target.roundRect(-6.5, -11, 13, 22, 3);
        else target.rect(-6.5, -11, 13, 22);
        target.fill();
        target.stroke();
        target.beginPath();
        target.moveTo(-2.2, -8);
        target.lineTo(2.2, -8);
        target.moveTo(-2.5, 8);
        target.lineTo(2.5, 8);
        target.stroke();
      } else {
        target.fillRect(-9, -9, 18, 12);
        target.strokeRect(-9, -9, 18, 12);
        target.beginPath();
        target.moveTo(-12.5, 6);
        target.lineTo(12.5, 6);
        target.lineTo(10, 3);
        target.lineTo(-10, 3);
        target.closePath();
        target.fill();
        target.stroke();
      }

      target.fillStyle = "#9db8ab";
      target.font = '600 8.5px ui-monospace, "SF Mono", Menlo, monospace';
      target.textAlign = "center";
      target.fillText(LANE_NAMES[kind], 0, 31);
      target.restore();
    }

    function drawGlobeNode(target, cx, cy) {
      target.save();
      target.translate(cx, cy);
      target.beginPath();
      target.arc(0, 0, 22, 0, Math.PI * 2);
      target.fillStyle = "#16281f";
      target.fill();
      target.lineWidth = 1.5;
      target.strokeStyle = "rgba(60, 224, 129, 0.55)";
      target.stroke();

      target.strokeStyle = "#8ff0b4";
      target.lineWidth = 1.35;
      target.beginPath();
      target.arc(0, 0, 12, 0, Math.PI * 2);
      target.stroke();
      target.beginPath();
      target.ellipse(0, 0, 5.5, 12, 0, 0, Math.PI * 2);
      target.stroke();
      target.beginPath();
      target.moveTo(-12, 0);
      target.lineTo(12, 0);
      target.stroke();
      target.restore();
    }

    function rebuildStaticLayer() {
      if (!bgCtx) return;
      bgCache.width = canvas.width;
      bgCache.height = canvas.height;
      bgCtx.setTransform(dpr, 0, 0, dpr, 0, 0);

      const bgGrad = bgCtx.createRadialGradient(width * 0.5, height * 0.5, 12, width * 0.5, height * 0.5, Math.max(width, height) * 0.68);
      bgGrad.addColorStop(0, "#0c1c14");
      bgGrad.addColorStop(1, "#060b09");
      bgCtx.fillStyle = bgGrad;
      bgCtx.fillRect(0, 0, width, height);

      const { compact, devX, laneStartX, midX, midY, rightX } = layoutCoords();

      bgCtx.font = '600 10.5px ui-monospace, "SF Mono", Menlo, monospace';
      bgCtx.textAlign = "left";
      bgCtx.fillStyle = "#9db8ab";
      bgCtx.fillText("DEVICES", 16, 24);
      bgCtx.textAlign = "right";
      bgCtx.fillText("INTERNET", width - 16, 24);

      for (let i = 0; i < 3; i += 1) {
        const y = laneY(i);
        bgCtx.beginPath();
        bgCtx.strokeStyle = "rgba(60, 224, 129, 0.24)";
        bgCtx.lineWidth = 1.5;
        bgCtx.setLineDash([5, 6]);
        bgCtx.moveTo(laneStartX, y);
        bgCtx.lineTo(midX, midY);
        bgCtx.lineTo(rightX, y);
        bgCtx.stroke();
        bgCtx.setLineDash([]);

        drawDeviceIcon(bgCtx, i, devX, y, compact);

        bgCtx.beginPath();
        bgCtx.fillStyle = "#3ce081";
        bgCtx.arc(rightX, y, 3.6, 0, Math.PI * 2);
        bgCtx.fill();
      }

      drawGlobeNode(bgCtx, rightX, midY);
    }

    function resizeCanvas() {
      const rect = canvas.getBoundingClientRect();
      width = Math.max(280, Math.round(rect.width || 760));
      height = Math.max(200, Math.round(rect.height || 300));
      dpr = Math.min(window.devicePixelRatio || 1, 1.5);
      canvas.width = Math.round(width * dpr);
      canvas.height = Math.round(height * dpr);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      pillCache.clear();
      buildHexSprites();
      rebuildStaticLayer();
    }

    if ("ResizeObserver" in window) {
      const ro = new ResizeObserver(() => {
        resizeCanvas();
        drawFrame();
      });
      ro.observe(canvas);
    } else {
      window.addEventListener("resize", () => {
        resizeCanvas();
        drawFrame();
      }, { passive: true });
    }
    resizeCanvas();

    function spawnPacket(forceAd, laneOverride, startOffset = 0) {
      if (packets.length >= 16) return;
      const isAd = typeof forceAd === "boolean" ? forceAd : Math.random() < 0.46;
      const list = isAd ? AD_DOMAINS : CLEAN_DOMAINS;
      const raw = list[Math.floor(Math.random() * list.length)];
      const domain = raw.length > 18 ? raw.slice(0, 17) + "…" : raw;
      const lane = typeof laneOverride === "number" ? laneOverride : Math.floor(Math.random() * 3);
      lanePulse[lane] = 1;
      packets.push({
        isAd,
        domain,
        sprite: getPillSprite(domain, isAd),
        lane,
        t: startOffset,
        speed: 0.25 + Math.random() * 0.08,
        decided: false
      });
    }

    function spawnBurstSparks(x, y) {
      if (sparks.length > 18) return;
      for (let i = 0; i < 8; i += 1) {
        const ang = (Math.PI * 2 * i) / 8 + (Math.random() - 0.5) * 0.3;
        const vel = 44 + Math.random() * 68;
        sparks.push({
          x,
          y,
          vx: Math.cos(ang) * vel,
          vy: Math.sin(ang) * vel,
          life: 1,
          color: i % 2 === 0 ? "#ff4d5f" : "#ff5fa8"
        });
      }
    }

    function drawFrame() {
      if (bgCtx) {
        ctx.drawImage(bgCache, 0, 0, width, height);
      }

      const { devX, laneStartX, midX, midY, rightX } = layoutCoords();

      for (let i = 0; i < 3; i += 1) {
        const p = lanePulse[i];
        if (p > 0.06) {
          ctx.beginPath();
          ctx.arc(devX, laneY(i), 21 + ((1 - p) * 9) | 0, 0, Math.PI * 2);
          ctx.strokeStyle = "rgba(63, 198, 234," + (p * 0.52).toFixed(2) + ")";
          ctx.lineWidth = 1.5;
          ctx.stroke();
        }
      }

      for (let i = 0; i < packets.length; i += 1) {
        const p = packets[i];
        if (p.t < 0) continue;
        const yLane = laneY(p.lane);
        let x;
        let y;
        if (p.t <= 0.5) {
          const u = p.t * 2;
          x = (laneStartX + (midX - laneStartX) * u + 0.5) | 0;
          y = (yLane + (midY - yLane) * u + 0.5) | 0;
        } else {
          const u = (p.t - 0.5) * 2;
          x = (midX + (rightX - midX) * u + 0.5) | 0;
          y = (midY + (yLane - midY) * u + 0.5) | 0;
        }
        ctx.fillStyle = p.isAd ? "#ff4d5f" : "#3ce081";
        ctx.fillRect(x - 4, y - 4, 8, 8);

        if (p.sprite) {
          ctx.drawImage(p.sprite.canvas, x - ((p.sprite.w * 0.5) | 0), y - 24, p.sprite.w, p.sprite.h);
        }
      }

      if (sparks.length > 0) {
        for (let i = 0; i < sparks.length; i += 1) {
          const s = sparks[i];
          ctx.globalAlpha = s.life > 0 ? s.life : 0;
          ctx.fillStyle = s.color;
          ctx.fillRect((s.x - 2) | 0, (s.y - 2) | 0, 4, 4);
        }
        ctx.globalAlpha = 1;
      }

      const hex = nodePulse > 0.2 ? hexSprites.hit : hexSprites.idle;
      if (hex) {
        const half = (hex.size * 0.5) | 0;
        ctx.drawImage(hex.canvas, (midX - half) | 0, (midY - half) | 0, hex.size, hex.size);
      }
    }

    function stepSimulation(dt) {
      const scaled = dt * speed;
      nodePulse = Math.max(0, nodePulse - dt * 2.8);
      for (let i = 0; i < 3; i += 1) {
        lanePulse[i] = Math.max(0, lanePulse[i] - dt * 1.9);
      }
      spawnTimer -= scaled;
      if (spawnTimer <= 0) {
        spawnPacket();
        spawnTimer = 0.72;
      }

      const { midX, midY } = layoutCoords();
      let countersDirty = false;

      for (let i = packets.length - 1; i >= 0; i -= 1) {
        const p = packets[i];
        p.t += p.speed * scaled;
        if (!p.decided && p.t >= 0.5) {
          p.decided = true;
          if (p.isAd) {
            blockedCount += 1;
            countersDirty = true;
            nodePulse = 1;
            spawnBurstSparks(midX, midY);
            packets.splice(i, 1);
            continue;
          } else {
            forwardedCount += 1;
            countersDirty = true;
          }
        }
        if (p.t >= 1) {
          packets.splice(i, 1);
        }
      }

      if (countersDirty) syncCounters();

      for (let i = sparks.length - 1; i >= 0; i -= 1) {
        const s = sparks[i];
        s.x += s.vx * dt;
        s.y += s.vy * dt;
        s.life -= dt * 2.2;
        if (s.life <= 0) sparks.splice(i, 1);
      }
    }

    function loop(ts) {
      rafId = 0;
      if (paused || !inView || !tabVisible) return;
      const dt = lastTs ? Math.min(0.05, (ts - lastTs) / 1000) : 0.016;
      lastTs = ts;
      stepSimulation(dt);
      drawFrame();
      rafId = window.requestAnimationFrame(loop);
    }

    function ensureLoop() {
      if (!paused && inView && tabVisible && !rafId) {
        lastTs = 0;
        rafId = window.requestAnimationFrame(loop);
      }
    }

    spawnPacket(true, 0, 0.24);
    spawnPacket(false, 1, 0.66);
    spawnPacket(false, 2, 0.18);
    drawFrame();
    ensureLoop();

    if (simToggle) {
      simToggle.addEventListener("click", () => {
        paused = !paused;
        syncToggleUi();
        if (paused) drawFrame();
        else ensureLoop();
      });
    }

    if (simSpeed) {
      simSpeed.addEventListener("change", () => {
        const parsed = parseFloat(simSpeed.value);
        speed = Number.isFinite(parsed) && parsed > 0 ? parsed : 1;
      });
    }

    if (simBurst) {
      simBurst.addEventListener("click", () => {
        for (let i = 0; i < 8; i += 1) {
          spawnPacket(true, i % 3, -(i * 0.055));
        }
        drawFrame();
        ensureLoop();
      });
    }

    document.addEventListener("visibilitychange", () => {
      tabVisible = !document.hidden;
      ensureLoop();
    });

    if ("IntersectionObserver" in window && simCard) {
      const visObs = new IntersectionObserver((entries) => {
        inView = entries.some((e) => e.isIntersecting);
        ensureLoop();
      }, { threshold: 0.05 });
      visObs.observe(simCard);
    }
  }
  /* Shared log helper (capped at 400 lines, autoscroll unless scrolled up) */
  function appendLog(container, text, cls = "") {
    if (!container) return;
    const nearBottom = container.scrollHeight - container.scrollTop - container.clientHeight < 36;
    const line = document.createElement("div");
    line.className = "log-line" + (cls ? " " + cls : "");
    line.textContent = text;
    container.appendChild(line);
    while (container.childNodes.length > 400) {
      container.removeChild(container.firstChild);
    }
    if (nearBottom) {
      container.scrollTop = container.scrollHeight;
    }
  }

  /* Multi-board definitions (M7) + manifest-driven flasher */
  const STANDARD_BLOCKLIST_COUNT = "222,631";

  function resolveFirmwarePath(boardId, file) {
    const parts = ("firmware/" + boardId + "/" + file).split("/");
    const out = [];
    for (let i = 0; i < parts.length; i += 1) {
      const part = parts[i];
      if (!part || part === ".") continue;
      if (part === "..") {
        if (out.length > 0) out.pop();
      } else {
        out.push(part);
      }
    }
    return out.join("/");
  }

  const BOARDS = {
  esp32c5: { id:"esp32c5", label:"XIAO ESP32-C5", chip:"ESP32-C5", esptoolChip:"esp32c5",
    flash:"8 MB", psram:"8 MB", usb:"native USB", bootloader:"0x2000", cores:1, oled:false,
    ota:true, blocks:"5.94 MB", status:"shipping & tested",
    manifest:"firmware/esp32c5/manifest.json",
    files:[
      {file:"bootloader.bin",address:"0x2000",size:"~22 KB",purpose:"Second-stage ESP32-C5 bootloader"},
      {file:"partitions.bin",address:"0x8000",size:"3 KB",purpose:"Custom table needed for the blocks region"},
      {file:"boot_app0.bin",address:"0xE000",size:"8 KB",purpose:"otadata selector pointing at app0"},
      {file:"app.bin",address:"0x10000",size:"~1.37 MB",purpose:"ESP-Adblock M10b firmware image"},
      {file:"../lists/standard/blocklist.bin",address:"0x210000",size:"1.78 MB",purpose:"Compiled binary hash set (222,631 domains)"}]},
  esp32: { id:"esp32", label:"ESP32 Dev Module", chip:"ESP32", esptoolChip:"esp32",
    flash:"4 MB", psram:"no PSRAM", usb:"UART bridge (CP210x/CH340)", bootloader:"0x1000", cores:2,
    oled:false, ota:false, blocks:"4 MB layout", status:"awaiting sign-off",
    manifest:"firmware/esp32/manifest.json",
    files:[
      {file:"bootloader.bin",address:"0x1000",size:"~24 KB",purpose:"Second-stage ESP32 bootloader"},
      {file:"partitions.bin",address:"0x8000",size:"3 KB",purpose:"Single-app 4 MB partition table"},
      {file:"app.bin",address:"0x10000",size:"~1.22 MB",purpose:"ESP-Adblock M10b firmware image"},
      {file:"../lists/standard/blocklist.bin",address:"0x1B0000",size:"1.78 MB",purpose:"Compiled binary hash set (222,631 domains)"}]},
  esp32c3: { id:"esp32c3", label:"ESP32-C3 SuperMini", chip:"ESP32-C3", esptoolChip:"esp32c3",
    flash:"4 MB", psram:"no PSRAM", usb:"native USB", bootloader:"0x0", cores:1, oled:false,
    ota:false, blocks:"4 MB layout", status:"awaiting sign-off",
    manifest:"firmware/esp32c3/manifest.json",
    files:[
      {file:"bootloader.bin",address:"0x0",size:"~20 KB",purpose:"Second-stage ESP32-C3 bootloader"},
      {file:"partitions.bin",address:"0x8000",size:"3 KB",purpose:"Single-app 4 MB partition table"},
      {file:"app.bin",address:"0x10000",size:"~1.32 MB",purpose:"ESP-Adblock M10b firmware image"},
      {file:"../lists/standard/blocklist.bin",address:"0x1B0000",size:"1.78 MB",purpose:"Compiled binary hash set (222,631 domains)"}]},
  esp32c3o: { id:"esp32c3o", label:"ESP32-C3 SuperMini OLED", chip:"ESP32-C3", esptoolChip:"esp32c3",
    flash:"4 MB", psram:"no PSRAM", usb:"native USB", bootloader:"0x0", cores:1, oled:true,
    oledSpec:"SSD1306 72×40 (0.42 inch) · I2C 0x3C · SDA GPIO5 · SCL GPIO6",
    ota:false, blocks:"4 MB layout", status:"awaiting sign-off",
    manifest:"firmware/esp32c3o/manifest.json",
    files:[
      {file:"bootloader.bin",address:"0x0",size:"~20 KB",purpose:"Second-stage ESP32-C3 bootloader"},
      {file:"partitions.bin",address:"0x8000",size:"3 KB",purpose:"Single-app 4 MB partition table"},
      {file:"app.bin",address:"0x10000",size:"~1.34 MB",purpose:"ESP-Adblock M10b + 72×40 (0.42 inch) SSD1306 OLED firmware"},
      {file:"../lists/standard/blocklist.bin",address:"0x1B0000",size:"1.78 MB",purpose:"Compiled binary hash set (222,631 domains)"}]},
  esp32c6: { id:"esp32c6", label:"XIAO ESP32-C6", chip:"ESP32-C6", esptoolChip:"esp32c6",
    flash:"4 MB", psram:"no PSRAM", usb:"native USB", bootloader:"0x0", cores:1, oled:false,
    ota:false, blocks:"4 MB layout", status:"awaiting sign-off",
    manifest:"firmware/esp32c6/manifest.json",
    files:[
      {file:"bootloader.bin",address:"0x0",size:"~22 KB",purpose:"Second-stage ESP32-C6 bootloader"},
      {file:"partitions.bin",address:"0x8000",size:"3 KB",purpose:"Single-app 4 MB partition table"},
      {file:"app.bin",address:"0x10000",size:"~1.30 MB",purpose:"ESP-Adblock M10b firmware image"},
      {file:"../lists/standard/blocklist.bin",address:"0x1B0000",size:"1.78 MB",purpose:"Compiled binary hash set (222,631 domains)"}]},
  esp32s3: { id:"esp32s3", label:"ESP32-S3 Dev Module", chip:"ESP32-S3", esptoolChip:"esp32s3",
    flash:"8 MB", psram:"8 MB", usb:"native USB", bootloader:"0x0", cores:2, oled:false,
    ota:true, blocks:"5.94 MB", status:"awaiting sign-off",
    manifest:"firmware/esp32s3/manifest.json",
    files:[
      {file:"bootloader.bin",address:"0x0",size:"~22 KB",purpose:"Second-stage ESP32-S3 bootloader"},
      {file:"partitions.bin",address:"0x8000",size:"3 KB",purpose:"Custom table needed for the blocks region"},
      {file:"boot_app0.bin",address:"0xE000",size:"8 KB",purpose:"otadata selector pointing at app0"},
      {file:"app.bin",address:"0x10000",size:"~1.20 MB",purpose:"ESP-Adblock M10b firmware image"},
      {file:"../lists/standard/blocklist.bin",address:"0x210000",size:"1.78 MB",purpose:"Compiled binary hash set (222,631 domains)"}]}
};

  const CHIP_FAMILY = {"ESP32":"esp32","ESP32-C3":"esp32c3","ESP32-C5":"esp32c5","ESP32-C6":"esp32c6","ESP32-S3":"esp32s3"};

  let activeId = "esp32c5";

  /* Flasher elements */
  const boardSelect = $("#boardSelect");
  const boardTableBody = $("#boardTableBody");
  const boardDlGrid = $("#boardDlGrid");
  const boardManualPre = $("#boardManualPre");
  const autodetectBanner = $("#autodetectBanner");
  const flashBtn = $("#flashBtn");
  const flashLog = $("#flashLog");
  const flashSteps = $$("#flashSteps li");
  const flashProgressBar = $("#flashProgressBar");
  const flashProgressTrack = $("#flashProgressTrack");
  const flashProgressPct = $("#flashProgressPct");
  const noSerialFallback = $("#noSerialFallback");

  /* Console elements */
  const connectBtn = $("#connectBtn");
  const disconnectBtn = $("#disconnectBtn");
  const connDot = $("#connDot");
  const connLabel = $("#connLabel");
  const connPort = $("#connPort");
  const connBoard = $("#connBoard");
  const consoleLog = $("#consoleLog");
  const cmdPing = $("#cmdPing");
  const cmdStats = $("#cmdStats");
  const cmdWifiInfo = $("#cmdWifiInfo");
  const liveStatsToggle = $("#liveStatsToggle");
  const clearLogBtn = $("#clearLogBtn");
  const cmdWifiClear = $("#cmdWifiClear");
  const cmdReboot = $("#cmdReboot");
  const wifiForm = $("#wifiForm");
  const wifiSsid = $("#wifiSsid");
  const wifiPass = $("#wifiPass");
  const wifiStatic = $("#wifiStatic");
  const staticFields = $("#staticFields");
  const staticIp = $("#staticIp");
  const staticGw = $("#staticGw");
  const staticMask = $("#staticMask");
  const tokenForm = $("#tokenForm");
  const tokenInput = $("#tokenInput");
  const tokenGet = $("#tokenGet");
  const tokenReveal = $("#tokenReveal");
  const tokenSave = $("#tokenSave");
  const rawCmdForm = $("#rawCmdForm");
  const rawCmdInput = $("#rawCmdInput");

  const stIp = $("#stIp");
  const stQueries = $("#stQueries");
  const stBlocked = $("#stBlocked");
  const stForwarded = $("#stForwarded");
  const stCached = $("#stCached");
  const stBlocklist = $("#stBlocklist");
  const stHeap = $("#stHeap");
  const stUptime = $("#stUptime");

  /* DoH upstream (M10b) */
  const dohOk = $("#dohOk");
  const dohErr = $("#dohErr");
  const dohFallback = $("#dohFallback");
  const dohConns = $("#dohConns");
  const dohConsoleLine = $("#dohConsoleLine");

  /* Auto-update card (M9b) */
  const auInstalledCount = $("#auInstalledCount");
  const auInstalledSha = $("#auInstalledSha");
  const auAvailableCount = $("#auAvailableCount");
  const auAvailableSha = $("#auAvailableSha");
  const auLastCheck = $("#auLastCheck");
  const auLastResult = $("#auLastResult");
  const auManifestMeta = $("#auManifestMeta");
  const auCfgNote = $("#auCfgNote");
  const auHint = $("#auHint");
  const auCheckBtn = $("#auCheckBtn");
  const auUpdateBtn = $("#auUpdateBtn");
  const auRollbackBtn = $("#auRollbackBtn");

  if (!hasSerial) {
    if (flashBtn) flashBtn.disabled = true;
    if (connectBtn) connectBtn.disabled = true;
    if (tokenGet) tokenGet.disabled = true;
    if (tokenReveal) tokenReveal.disabled = true;
    if (tokenSave) tokenSave.disabled = true;
    if (auCheckBtn) auCheckBtn.disabled = true;
    if (auUpdateBtn) auUpdateBtn.disabled = true;
    if (auRollbackBtn) auRollbackBtn.disabled = true;
    if (noSerialFallback) noSerialFallback.hidden = false;
  }

  function setConnBoard(label) {
    if (!connBoard) return;
    if (label) {
      connBoard.textContent = label;
      connBoard.hidden = false;
    } else {
      connBoard.textContent = "";
      connBoard.hidden = true;
    }
  }

  function escapeHtml(s) {
    return String(s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  function renderBoardSection(id) {
    const b = BOARDS[id] || BOARDS.esp32c5;
    if (boardSelect && boardSelect.value !== b.id) {
      boardSelect.value = b.id;
    }


    if (boardTableBody) {
      boardTableBody.innerHTML = b.files.map((f) => {
        const baseName = f.file.split("/").pop();
        const displayFile = f.file.indexOf("/") !== -1 ? baseName : f.file;
        return (
          "<tr>" +
            "<td><code>" + escapeHtml(displayFile) + "</code></td>" +
            "<td><code>" + escapeHtml(f.address) + "</code></td>" +
            "<td>" + escapeHtml(f.size) + "</td>" +
            "<td>" + escapeHtml(f.purpose) + "</td>" +
          "</tr>"
        );
      }).join("");
    }

    if (boardDlGrid) {
      boardDlGrid.innerHTML = b.files.map((f) => {
        const relPath = resolveFirmwarePath(b.id, f.file);
        const baseName = f.file.split("/").pop();
        const label = f.file.indexOf("/") !== -1 ? baseName : relPath;
        const meta = baseName === "blocklist.bin"
          ? f.address + " · " + f.size + " / " + STANDARD_BLOCKLIST_COUNT
          : f.address + " · " + f.size;
        return (
          '<a class="card dl-card" href="' + escapeHtml(relPath) + '" download>' +
            '<svg class="ico acc-ico" aria-hidden="true"><use href="#i-download"/></svg>' +
            '<span class="mono dl-name">' + escapeHtml(label) + "</span>" +
            '<span class="mono dl-meta">' + escapeHtml(meta) + "</span>" +
          "</a>"
        );
      }).join("");
    }

    if (boardManualPre) {
      const codeEl = $("code", boardManualPre) || boardManualPre;
      const lines = ["esptool --chip " + b.esptoolChip + " --baud 921600 write_flash -z \\"];
      b.files.forEach((f, idx) => {
        const pad = f.address.padEnd(8, " ");
        const relPath = resolveFirmwarePath(b.id, f.file);
        const suffix = idx < b.files.length - 1 ? " \\" : "";
        lines.push("  " + pad + " " + relPath + suffix);
      });
      codeEl.textContent = lines.join("\n");
    }
  }

  if (boardSelect) {
    boardSelect.addEventListener("change", () => {
      activeId = BOARDS[boardSelect.value] ? boardSelect.value : "esp32c5";
      if (autodetectBanner) autodetectBanner.hidden = true;
      renderBoardSection(activeId);
    });
  }
  renderBoardSection(activeId);

  function setFlashStep(activeName, doneNames) {
    flashSteps.forEach((li) => {
      const name = li.getAttribute("data-step");
      li.classList.toggle("active", name === activeName);
      li.classList.toggle("done", doneNames.includes(name));
    });
  }

  function setFlashProgress(pct) {
    const clamped = Math.max(0, Math.min(100, Math.round(pct)));
    if (flashProgressBar) flashProgressBar.style.width = clamped + "%";
    if (flashProgressTrack) flashProgressTrack.setAttribute("aria-valuenow", String(clamped));
    if (flashProgressPct) flashProgressPct.textContent = clamped + "%";
  }

  async function loadEsptoolModule() {
    const urls = [
      "https://unpkg.com/esptool-js@0.7.1/bundle.js",
      "https://cdn.jsdelivr.net/npm/esptool-js@0.7.1/bundle.js"
    ];
    let lastErr;
    for (let i = 0; i < urls.length; i += 1) {
      try {
        return await import(urls[i]);
      } catch (err) {
        lastErr = err;
      }
    }
    throw lastErr || new Error("Unable to load esptool-js 0.7.1");
  }

  async function loadManifest(id) {
    const b = BOARDS[id] || BOARDS.esp32c5;
    const res = await fetch(b.manifest, { cache: "no-store" });
    if (!res.ok) {
      throw new Error("Failed to fetch " + b.manifest + " (HTTP " + res.status + ")");
    }
    return res.json();
  }

  async function fetchManifestFiles(id, man) {
    const rawList = (man && (man.files || man.flash_files)) || [];
    const files = Array.isArray(rawList) ? rawList : [];
    if (files.length === 0) {
      throw new Error("Manifest for " + id + " contains no files");
    }
    /* Fetch every manifest file in parallel: the standard list is ~1.8 MB of
     * incompressible hash data, so a serial for-loop dominated the pre-flash
     * wait. Promise.all preserves manifest order in fileArray. */
    return Promise.all(files.map(async (f) => {
      const relPath = resolveFirmwarePath(id, f.file);
      const rawAddr = (f.offset !== undefined) ? f.offset : f.address;
      const addr = typeof rawAddr === "number" ? rawAddr : parseInt(rawAddr, 16);
      const res = await fetch(relPath, { cache: "no-store" });
      if (!res.ok) {
        throw new Error("Failed to fetch " + relPath + " (HTTP " + res.status + ")");
      }
      const buf = await res.arrayBuffer();
      appendLog(flashLog, "[download] " + relPath + " @ " + rawAddr + " (" + buf.byteLength + " B)", "log-dim");
      return { address: addr, data: new Uint8Array(buf) };
    }));
  }

  function resolveChipFamily(chipName) {
    const upper = String(chipName || "").toUpperCase();
    const keys = Object.keys(CHIP_FAMILY).sort((a, b) => b.length - a.length);
    for (let i = 0; i < keys.length; i += 1) {
      if (upper.includes(keys[i])) return keys[i];
    }
    return "";
  }

  let flashBusy = false;

  /* Serial Console State */
  let serialPort = null;
  let serialReader = null;
  let serialWriter = null;
  let readLoopActive = false;
  let rxBuffer = "";
  let livePollTimer = 0;
  let liveEnabled = false;
  let appReady = false;
  let probeFired = false;
  let seenFirmwareBanner = false;
  let lastOkTs = 0;
  let connSessionId = 0;
  let fallbackProbeTimer = 0;
  let portOpen = false;
  let currentPortLabel = "115200 baud";
  let provMode = false;
  let provHintLogged = false;
  let reconnectInFlight = false;
  const pendingQueue = [];
  const AU_MANIFEST_URL = "firmware/lists/standard/list-manifest.json";
  const AU_BUSY_TIMEOUT_MS = 180000;
  let auBusy = false;
  let auBusyTimer = 0;
  let auConfig = null;
  let dohEndpoint = "";
  let dohCounters = null;
  let lastKnownPsram = null;

  function setConnState(state, portText) {
    if (connDot) {
      connDot.classList.remove("connected", "err");
      if (state === "connected") connDot.classList.add("connected");
      if (state === "err") connDot.classList.add("err");
    }
    if (connLabel) {
      if (state === "connected") connLabel.textContent = "Connected";
      else if (state === "connecting") connLabel.textContent = "Connecting…";
      else if (state === "err") connLabel.textContent = "Connection error";
      else connLabel.textContent = "Disconnected";
    }
    if (connPort && typeof portText === "string") {
      connPort.textContent = portText;
      /* The transient "waiting for board" text must never become the reusable
       * label: the first OK always switches to an explicit live label. */
      if (state !== "connecting") currentPortLabel = portText;
    }
    if (connectBtn) connectBtn.disabled = !hasSerial || portOpen;
    if (disconnectBtn) disconnectBtn.disabled = !portOpen;
    syncAutoUpdateButtons();
  }

  function escapeQuoted(v) {
    return String(v).replace(/\\/g, "\\\\").replace(/"/g, '\\"');
  }

  function parseKvPairs(str) {
    const out = {};
    const re = /([A-Za-z0-9_]+)=(?:"((?:\\.|[^"\\])*)"|(\S+))/g;
    let m;
    while ((m = re.exec(str)) !== null) {
      const k = m[1];
      out[k] = m[2] !== undefined ? m[2].replace(/\\(["\\])/g, "$1") : m[3];
    }
    return out;
  }

  function formatUptime(msRaw) {
    const ms = Number(msRaw);
    if (!Number.isFinite(ms) || ms < 0) return "—";
    const totalSec = Math.floor(ms / 1000);
    const d = Math.floor(totalSec / 86400);
    const h = Math.floor((totalSec % 86400) / 3600);
    const m = Math.floor((totalSec % 3600) / 60);
    const s = totalSec % 60;
    if (d > 0) return d + "d " + h + "h";
    if (h > 0) return h + "h " + m + "m";
    return m + "m " + s + "s";
  }

  function shortSha(sha) {
    const s = String(sha || "").trim();
    if (!s || s === "none") return "—";
    return s.length > 12 ? s.slice(0, 12) + "…" : s;
  }

  function formatCount(v) {
    if (v === undefined || v === null || v === "") return null;
    const n = Number(v);
    if (!Number.isFinite(n)) return null;
    return n.toLocaleString("en-US");
  }

  function formatIsoUtc(iso) {
    if (!iso) return "";
    const d = new Date(iso);
    if (Number.isNaN(d.getTime())) return String(iso);
    return d.toISOString().slice(0, 16).replace("T", " ") + " UTC";
  }

  function applyShaCell(el, sha) {
    if (!el || sha === undefined || sha === null) return;
    const s = String(sha).trim();
    if (!s || s === "none") {
      el.textContent = "none";
      el.title = "No verified installed image (embedded fallback)";
      return;
    }
    el.textContent = shortSha(s);
    el.title = s;
  }

  function applyLastCheck(v) {
    if (!auLastCheck) return;
    const n = Number(v);
    if (!Number.isFinite(n) || n <= 0) {
      auLastCheck.textContent = "never";
      auLastCheck.removeAttribute("title");
      return;
    }
    auLastCheck.textContent = new Date(n * 1000).toLocaleString();
    try {
      auLastCheck.title = new Date(n * 1000).toISOString();
    } catch (_) {}
  }

  function syncAutoUpdateButtons() {
    const connected = Boolean(hasSerial && serialPort && serialWriter);
    const blocked = !connected || auBusy;
    if (auCheckBtn) auCheckBtn.disabled = blocked;
    if (auUpdateBtn) auUpdateBtn.disabled = blocked;
    if (auRollbackBtn) auRollbackBtn.disabled = blocked;
    if (!auHint) return;
    if (!hasSerial) {
      auHint.textContent = "Web Serial is unavailable in this browser — published manifest info still loads; run update commands from a serial terminal (see docs/SERIAL_PROTOCOL.md).";
    } else if (!connected) {
      auHint.textContent = "Connect the USB serial console in §05 to run Check now, Update now, or Rollback against this board.";
    } else if (auBusy) {
      auHint.textContent = "Update task running — waiting for EVENT update_result (DNS answers pause ~10–30 s during flash swaps)…";
    } else {
      auHint.textContent = "Connected — commands run asynchronously; watch the §05 console for [autoupd] logs and EVENT update_result.";
    }
  }

  function applyAutoupdPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.enabled !== undefined) {
      auConfig = {
        enabled: kv.enabled === "1",
        intervalH: Number(kv.interval_h) || 0
      };
    }
    if (kv.busy !== undefined) auBusy = kv.busy === "1";
    if (auCfgNote && auConfig) {
      auCfgNote.textContent = auConfig.enabled
        ? "Scheduled checks: enabled every " + auConfig.intervalH + " h (first check ~30 s after boot)."
        : "Scheduled checks: disabled; manual Check / Update / Rollback still work.";
    }
    syncAutoUpdateButtons();
  }

  function updateResultMessage(result) {
    switch (result) {
      case "updated": return { msg: "Blocklist updated", kind: "ok" };
      case "available": return { msg: "Blocklist update available", kind: "ok" };
      case "up_to_date": return { msg: "Blocklist is up to date", kind: "ok" };
      case "rolled_back": return { msg: "Update failed self-test or SHA — rolled back to previous list", kind: "warn" };
      case "rollback_ok": return { msg: "Rolled back to previous list", kind: "ok" };
      case "already_prev": return { msg: "Board is already on the previous list", kind: "ok" };
      case "verify_failed": return { msg: "Update failed SHA verification", kind: "err" };
      case "selftest_failed": return { msg: "Update failed must-resolve self-test", kind: "err" };
      case "download_failed": return { msg: "Blocklist download failed", kind: "err" };
      case "check_failed": return { msg: "Update check failed", kind: "err" };
      case "bad_manifest": return { msg: "Manifest invalid or wrong tier", kind: "err" };
      case "heap_low": return { msg: "Free heap below 60 KB — update aborted", kind: "err" };
      case "no_wifi": return { msg: "Board is not connected to Wi-Fi", kind: "err" };
      case "rollback_failed": return { msg: "Update failed and rollback failed — check console log", kind: "err" };
      default: return { msg: "Update result: " + (result || "unknown"), kind: "warn" };
    }
  }

  function clearAutoUpdateBusy() {
    auBusy = false;
    if (auBusyTimer) {
      window.clearTimeout(auBusyTimer);
      auBusyTimer = 0;
    }
    syncAutoUpdateButtons();
  }

  function markAutoUpdateBusy() {
    auBusy = true;
    if (auBusyTimer) window.clearTimeout(auBusyTimer);
    auBusyTimer = window.setTimeout(() => {
      auBusyTimer = 0;
      if (!auBusy) return;
      auBusy = false;
      syncAutoUpdateButtons();
      showToast("Still waiting for update_result — check the §05 console log", "warn", 4200);
    }, AU_BUSY_TIMEOUT_MS);
    syncAutoUpdateButtons();
  }

  function applyUpdateResultEvent(kv) {
    const result = kv.result || "";
    if (kv.installed_sha !== undefined) applyShaCell(auInstalledSha, kv.installed_sha);
    if (kv.last_check_at !== undefined) applyLastCheck(kv.last_check_at);
    if (result && auLastResult) auLastResult.textContent = result;
    clearAutoUpdateBusy();
    const info = updateResultMessage(result);
    showToast(info.msg, info.kind, info.kind === "ok" ? 3200 : 4600);
    if (serialPort && serialWriter) {
      sendSerialCmd("STATS", { silent: true }).catch(() => {});
    }
  }

  function sendUpdateVerb(verb) {
    if (!hasSerial || !serialPort || !serialWriter) {
      showToast("Connect the USB serial console in §05 first", "warn");
      return;
    }
    if (auBusy) {
      showToast("An update operation is already running", "warn");
      return;
    }
    markAutoUpdateBusy();
    sendSerialCmd(verb).then(() => {}).catch(() => {
      clearAutoUpdateBusy();
    });
  }

  async function loadAvailableManifest() {
    try {
      const res = await fetch(AU_MANIFEST_URL, { cache: "no-store" });
      if (!res.ok) throw new Error("HTTP " + res.status);
      const man = await res.json();
      const count = formatCount(man && man.count);
      const bytes = formatCount(man && man.bytes);
      const sha = (man && typeof man.sha256 === "string") ? man.sha256.trim() : "";
      const shaOk = /^[0-9a-fA-F]{64}$/.test(sha);
      if (count === null || !shaOk) throw new Error("invalid manifest");
      if (auAvailableCount) {
        auAvailableCount.textContent = count;
        auAvailableCount.title = bytes ? bytes + " bytes" : "";
      }
      if (auAvailableSha) {
        auAvailableSha.textContent = shortSha(sha);
        auAvailableSha.title = sha;
      }
      if (auManifestMeta) {
        const parts = [];
        const when = formatIsoUtc(man.published_at);
        if (when) parts.push("Published " + when);
        if (bytes) parts.push(bytes + " B");
        if (man.tier) parts.push("tier " + man.tier);
        auManifestMeta.textContent = parts.length
          ? parts.join(" · ")
          : "Published manifest loaded";
      }
    } catch (_) {
      if (auAvailableCount) {
        auAvailableCount.textContent = "—";
        auAvailableCount.removeAttribute("title");
      }
      if (auAvailableSha) {
        auAvailableSha.textContent = "—";
        auAvailableSha.removeAttribute("title");
      }
      if (auManifestMeta) {
        auManifestMeta.textContent = "Published manifest unavailable here — it is published by the monthly refresh workflow.";
      }
    }
  }

  function applyStatsPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.queries !== undefined && stQueries) stQueries.textContent = kv.queries;
    if (kv.blocked !== undefined && stBlocked) stBlocked.textContent = kv.blocked;
    if (kv.forwarded !== undefined && stForwarded) stForwarded.textContent = kv.forwarded;
    if (kv.cached !== undefined && stCached) stCached.textContent = kv.cached;
    if (kv.blocklist !== undefined) {
      if (stBlocklist) stBlocklist.textContent = kv.blocklist;
      const c = formatCount(kv.blocklist);
      if (c !== null && auInstalledCount) auInstalledCount.textContent = c;
    }
    if (kv.heap_free !== undefined && stHeap) stHeap.textContent = kv.heap_free + " B";
    if (kv.uptime_ms !== undefined && stUptime) stUptime.textContent = formatUptime(kv.uptime_ms);
    if (kv.installed_sha !== undefined) applyShaCell(auInstalledSha, kv.installed_sha);
    if (kv.last_check_at !== undefined) applyLastCheck(kv.last_check_at);
    if (kv.last_result !== undefined && auLastResult) auLastResult.textContent = kv.last_result;
    if (kv.doh_ok !== undefined || kv.doh_err !== undefined || kv.doh_fallback !== undefined || kv.doh_conns !== undefined) {
      dohCounters = {
        ok: kv.doh_ok !== undefined ? kv.doh_ok : "0",
        err: kv.doh_err !== undefined ? kv.doh_err : "0",
        fallback: kv.doh_fallback !== undefined ? kv.doh_fallback : "0",
        conns: kv.doh_conns !== undefined ? kv.doh_conns : "0"
      };
      renderDohConsole(kv);
    }
  }

  /* DoH is an 8 MB PSRAM-board feature: the runtime STATS psram_free is the
   * truth, with the selected board's manifest metadata as a pre-STATS guess. */
  function boardHasPsram(kv) {
    if (kv && kv.psram_free !== undefined) {
      lastKnownPsram = Number(kv.psram_free) > 0;
      return lastKnownPsram;
    }
    if (lastKnownPsram !== null) return lastKnownPsram;
    const b = BOARDS[activeId];
    return !(b && b.psram === "no PSRAM");
  }

  function setDohCells(hasPsram) {
    const cells = [dohOk, dohErr, dohFallback, dohConns];
    for (let i = 0; i < cells.length; i += 1) {
      if (!cells[i]) continue;
      if (!hasPsram) {
        cells[i].textContent = "n/a";
      } else if (dohCounters) {
        cells[i].textContent = [dohCounters.ok, dohCounters.err, dohCounters.fallback, dohCounters.conns][i];
      } else {
        cells[i].textContent = "—";
      }
    }
  }

  function renderDohConsole(kv) {
    if (!dohConsoleLine) return;
    if (!serialPort || !portOpen) {
      dohConsoleLine.hidden = true;
      return;
    }
    const hasPsram = boardHasPsram(kv);
    setDohCells(hasPsram);
    dohConsoleLine.hidden = false;
    if (!hasPsram) {
      dohConsoleLine.classList.add("log-dim");
      dohConsoleLine.textContent = "DoH upstream not available on this board (4 MB flash / no PSRAM) — upstream is plain DNS 1.1.1.1:53.";
      return;
    }
    dohConsoleLine.classList.remove("log-dim");
    const c = dohCounters || { ok: "0", err: "0", fallback: "0", conns: "0" };
    const endpoint = dohEndpoint || "https://cloudflare-dns.com/dns-query";
    dohConsoleLine.textContent = "DoH: ok=" + c.ok + " err=" + c.err +
      " fallback=" + c.fallback + " conns=" + c.conns + " · endpoint " + endpoint;
  }

  function applyDohPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.url) dohEndpoint = kv.url;
    if (kv.ok !== undefined) {
      dohCounters = {
        ok: kv.ok,
        err: kv.err !== undefined ? kv.err : "0",
        fallback: kv.fallback !== undefined ? kv.fallback : "0",
        conns: kv.conns !== undefined ? kv.conns : "0"
      };
    }
    renderDohConsole(null);
  }

  function applyWifiPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.ip && stIp) stIp.textContent = kv.ip;
    if (kv.ssid !== undefined && wifiSsid && !wifiSsid.matches(":focus")) {
      wifiSsid.value = kv.ssid;
    }
    if (kv.mode && connPort) {
      currentPortLabel = kv.mode + (kv.ip ? " · " + kv.ip : "");
      connPort.textContent = currentPortLabel;
    }
  }

  function applyTokenPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.token !== undefined && tokenInput) {
      tokenInput.value = kv.token;
      tokenInput.dataset.plain = kv.token;
      tokenInput.type = "password";
      if (tokenReveal) tokenReveal.textContent = "Reveal";
    }
  }

  function sweepStalePending() {
    const cutoff = Date.now() - 5000;
    while (pendingQueue.length > 0 && pendingQueue[0].ts < cutoff) {
      const stale = pendingQueue.shift();
      if (stale && typeof stale.reject === "function") {
        stale.reject(new Error("timeout"));
      }
    }
  }

  function stopLivePoll() {
    liveEnabled = false;
    if (livePollTimer) {
      window.clearInterval(livePollTimer);
      livePollTimer = 0;
    }
    if (liveStatsToggle) liveStatsToggle.setAttribute("aria-pressed", "false");
  }

  function startLivePoll() {
    if (livePollTimer) return;
    liveEnabled = true;
    if (liveStatsToggle) liveStatsToggle.setAttribute("aria-pressed", "true");
    livePollTimer = window.setInterval(() => {
      sweepStalePending();
      if (serialPort && serialWriter) {
        sendSerialCmd("STATS", { silent: true }).catch(() => {});
      }
    }, 2000);
  }

  function checkBannerLine(line) {
    if (!/=== esp-adblock/.test(line)) return false;
    seenFirmwareBanner = true;
    const m = line.match(/\(((?:[^()\\]|\\.)*)\)/);
    const fromBanner = m && m[1] ? m[1].replace(/\\(.)/g, "$1") : "";
    const label = fromBanner || (BOARDS[activeId] ? BOARDS[activeId].label : "");
    if (label) setConnBoard(label);
    appReady = true;
    if (!probeFired) {
      fireProbe(connSessionId);
    }
    return true;
  }

  /* Provisioning-aware console state: while the board is in soft-AP setup mode
   * bytes ARE flowing, so the reset nudge / "no data" degraded state must not
   * fire (pulsing reset re-enumerates native-USB boards into a reboot loop). */
  function setProvMode(on) {
    const next = Boolean(on);
    if (next === provMode) return;
    provMode = next;
    if (provMode) {
      if (connPort) connPort.textContent = "provisioning · esp-adblock-setup";
      if (!provHintLogged) {
        provHintLogged = true;
        appendLog(consoleLog, "[console] provisioning mode — set Wi-Fi below (WIFI_SET) or use the esp-adblock-setup portal", "log-ev");
      }
    } else {
      provHintLogged = false;
    }
  }

  function handleSerialLine(rawLine) {
    const line = rawLine.replace(/\r$/, "");
    if (!line) return;

    /* Provisioning mode tracking (clear on a successful join or [ready]). */
    if (/\[prov\]|prov_started|setup server/.test(line)) setProvMode(true);
    else if (line.includes("wifi_connected") || line.includes("[ready]")) setProvMode(false);

    if (line.startsWith("OK ")) {
      lastOkTs = Date.now();
      setConnState("connected", "115200 baud · live");
      const payload = line.slice(3);
      const entry = pendingQueue.shift();
      if (payload.includes("queries=") && payload.includes("blocked=")) applyStatsPayload(payload);
      else if (payload.includes("ssid=") || payload.trim() === "none") applyWifiPayload(payload);
      else if (payload.includes("token=")) applyTokenPayload(payload);
      else if (entry && entry.verb === "DOH_GET") applyDohPayload(payload);
      if (entry) {
        if (!entry.silent) appendLog(consoleLog, line, "log-ok");
        entry.resolve(payload);
      } else {
        appendLog(consoleLog, line, "log-ok");
      }
      return;
    }

    if (line.startsWith("ERR ")) {
      const errBody = line.slice(4);
      const entry = pendingQueue.shift();
      appendLog(consoleLog, line, "log-err");
      if (errBody === "psram_required") {
        showToast("DoH upstream needs an 8 MB PSRAM board — 4 MB boards use plain DNS", "warn", 5000);
      } else if (!entry || !entry.silent) {
        showToast("Serial error: " + errBody, "err", 4000);
      }
      if (entry) entry.reject(new Error(errBody));
      return;
    }

    if (line.startsWith("EVENT ")) {
      const body = line.slice(6);
      const kv = parseKvPairs(body);
      appendLog(consoleLog, line, "log-ev");
      if (body.includes("wifi_connected")) {
        if (kv.ip && stIp) stIp.textContent = kv.ip;
        setConnState("connected", kv.ip ? "Wi-Fi · " + kv.ip : "Wi-Fi connected");
      } else if (body.includes("wifi_failed")) {
        setConnState("err", "wifi_failed");
      } else if (body.includes("prov_started")) {
        showToast("Soft-AP provisioning started (esp-adblock-setup)", "warn", 3600);
      } else if (body.includes("prov_done")) {
        showToast("Provisioning saved", "ok", 2800);
      }
      if (body.startsWith("update_result") || kv.result !== undefined) {
        applyUpdateResultEvent(kv);
      }
      return;
    }

    checkBannerLine(line);
    appendLog(consoleLog, line, "log-dim");
  }

  function sendSerialCmd(cmd, opts = {}) {
    const silent = Boolean(opts.silent);
    const verb = cmd.trim().split(/\s+/)[0].toUpperCase();
    if (!serialPort || !serialWriter) {
      if (!silent) showToast("Connect the serial console first", "warn");
      return Promise.reject(new Error("not_connected"));
    }
    sweepStalePending();
    if (!silent) {
      appendLog(consoleLog, "› " + cmd, "log-tx");
    }
    const encoder = new TextEncoder();
    const p = new Promise((resolve, reject) => {
      pendingQueue.push({ verb, silent, ts: Date.now(), resolve, reject });
    });
    return serialWriter.write(encoder.encode(cmd + "\n")).then(() => p);
  }

  function runProbeSequence() {
    sendSerialCmd("PING", { silent: true }).catch(() => {});
    sendSerialCmd("STATS", { silent: true }).catch(() => {});
    sendSerialCmd("WIFI_GET", { silent: true }).catch(() => {});
    sendSerialCmd("TOKEN_GET", { silent: true }).catch(() => {});
    sendSerialCmd("AUTOUPD_GET", { silent: true }).then(applyAutoupdPayload).catch(() => {});
    sendSerialCmd("DOH_GET", { silent: true }).then(applyDohPayload).catch(() => {});
  }

  async function fireProbe(sid) {
    if (probeFired || sid !== connSessionId || !serialPort) return;
    probeFired = true;
    if (fallbackProbeTimer) {
      window.clearTimeout(fallbackProbeTimer);
      fallbackProbeTimer = 0;
    }
    runProbeSequence();
    startLivePoll();

    for (let retry = 0; retry < 2; retry += 1) {
      await new Promise((r) => window.setTimeout(r, 700));
      if (sid !== connSessionId || !serialPort) return;
      if (lastOkTs > 0) return;
      sendSerialCmd("PING", { silent: true }).catch(() => {});
    }

    await new Promise((r) => window.setTimeout(r, 700));
    if (sid !== connSessionId || !serialPort || lastOkTs > 0) return;

    /* Provisioning board: bytes are flowing and the serial loop may be busy
     * bringing up the AP. Never pulse reset (native-USB re-enumeration) and
     * never show the degraded "no data" state here. */
    if (provMode) return;

    /* The firmware banner was seen, so the board is alive and running the
     * app: it is just busy (typically joining Wi-Fi). On native-USB boards an
     * RTS pulse is a hardware reset, which would restart the boot and loop
     * forever. Only pulse RTS when the port is completely silent (ROM
     * bootloader / hard crash). */
    if (seenFirmwareBanner) {
      appendLog(consoleLog, "[console] board is alive (banner seen) but busy (likely connecting to Wi-Fi) — skipping hardware reset", "log-dim");
      return;
    }

    appendLog(consoleLog, "[console] no reply yet — pulsing reset signal...", "log-dim");
    try {
      await serialPort.setSignals({ requestToSend: true });
      await new Promise((r) => window.setTimeout(r, 120));
      await serialPort.setSignals({ requestToSend: false });
    } catch (_) {}

    await new Promise((r) => window.setTimeout(r, 600));
    if (sid !== connSessionId || !serialPort || lastOkTs > 0) return;
    runProbeSequence();

    await new Promise((r) => window.setTimeout(r, 900));
    if (sid !== connSessionId || !serialPort || lastOkTs > 0) return;
    if (provMode) return;
    stopLivePoll();
    setConnState("err", "no data — press RESET or re-plug, then Connect");
    appendLog(consoleLog, "[console] no data received — press RESET or re-plug USB, then click Connect", "log-err");
  }

  async function teardownSerial() {
    connSessionId += 1;
    appReady = false;
    probeFired = false;
    seenFirmwareBanner = false;
    lastOkTs = 0;
    if (fallbackProbeTimer) {
      window.clearTimeout(fallbackProbeTimer);
      fallbackProbeTimer = 0;
    }
    stopLivePoll();
    readLoopActive = false;
    while (pendingQueue.length > 0) {
      const item = pendingQueue.shift();
      if (item && typeof item.reject === "function") {
        item.reject(new Error("disconnected"));
      }
    }
    try {
      if (serialReader) {
        await serialReader.cancel();
        serialReader.releaseLock();
      }
    } catch (_) {}
    serialReader = null;
    try {
      if (serialWriter) {
        serialWriter.releaseLock();
      }
    } catch (_) {}
    serialWriter = null;
    try {
      if (serialPort) {
        await serialPort.close();
      }
    } catch (_) {}
    serialPort = null;
    rxBuffer = "";
    portOpen = false;
    if (dohConsoleLine) {
      dohConsoleLine.hidden = true;
      dohConsoleLine.textContent = "";
    }
    dohCounters = null;
    dohEndpoint = "";
    lastKnownPsram = null;
    if (dohOk) dohOk.textContent = "—";
    if (dohErr) dohErr.textContent = "—";
    if (dohFallback) dohFallback.textContent = "—";
    if (dohConns) dohConns.textContent = "—";
    if (auBusyTimer) {
      window.clearTimeout(auBusyTimer);
      auBusyTimer = 0;
    }
    auBusy = false;
    setConnBoard("");
    syncAutoUpdateButtons();
    setConnState("disconnected", "no port");
  }

  async function disconnectConsole() {
    await teardownSerial();
    setConnState("disconnected", "no port");
  }

  /* Device vanished during an in-flight reset/reconnect (or while a
   * provisioning board is re-enumerating): log quietly, reconnect silently,
   * and never spam error toasts. */
  async function quietSerialLoss() {
    await teardownSerial();
    setConnState("disconnected", "no port");
    reconnectAfterReboot({ silent: true });
  }

  async function connectConsole(existingPort = null) {
    if (!hasSerial) {
      showToast("Web Serial is not available in this browser", "warn");
      return false;
    }
    seenFirmwareBanner = false;
    try {
      const port = existingPort || await navigator.serial.requestPort();
      await teardownSerial();
      await port.open({ baudRate: 115200 });
      try {
        await port.setSignals({ dataTerminalReady: false, requestToSend: false });
      } catch (_) {}

      serialPort = port;
      serialWriter = port.writable.getWriter();
      serialReader = port.readable.getReader();
      rxBuffer = "";
      readLoopActive = true;
      portOpen = true;
      appReady = false;
      probeFired = false;
      lastOkTs = 0;
      const sid = connSessionId;

      setConnState("connecting", "115200 baud · waiting for board");
      appendLog(consoleLog, "[console] port opened at 115200 baud — waiting for board...", "log-ev");

      (async () => {
        const decoder = new TextDecoder();
        try {
          while (readLoopActive && serialReader) {
            const { value, done } = await serialReader.read();
            if (done) break;
            if (value) {
              rxBuffer += decoder.decode(value, { stream: true });
              const lines = rxBuffer.split("\n");
              rxBuffer = lines.pop() || "";
              for (let i = 0; i < lines.length; i += 1) {
                handleSerialLine(lines[i]);
              }
            }
          }
        } catch (err) {
          if (readLoopActive) {
            const quiet = reconnectInFlight || provMode;
            appendLog(consoleLog, "[console] read error: " + err.message, quiet ? "log-dim" : "log-err");
            if (quiet) {
              readLoopActive = false;
              quietSerialLoss();
            }
          }
        }
      })();

      fallbackProbeTimer = window.setTimeout(() => {
        if (sid === connSessionId && !probeFired) {
          fireProbe(sid);
        }
      }, 1200);

      return true;
    } catch (err) {
      await teardownSerial();
      if (err && err.name === "NotFoundError") {
        appendLog(consoleLog, "[console] port selection cancelled", "log-dim");
        setConnState("disconnected", "no port");
      } else {
        appendLog(consoleLog, "[console] connect failed: " + (err ? err.message : String(err)), "log-err");
        setConnState("err", "error");
      }
      return false;
    }
  }

  async function reconnectAfterReboot(opts = {}) {
    const silent = Boolean(opts.silent);
    if (!hasSerial || typeof navigator.serial.getPorts !== "function") return;
    reconnectInFlight = true;
    try {
      for (let attempt = 0; attempt < 8; attempt += 1) {
        await new Promise((r) => window.setTimeout(r, 900));
        if (serialPort) return;
        try {
          const ports = await navigator.serial.getPorts();
          if (ports && ports.length > 0) {
            const ok = await connectConsole(ports[ports.length - 1]);
            if (ok) {
              if (!silent) showToast("Reconnected after reboot", "ok");
              return;
            }
          }
        } catch (_) {}
      }
    } finally {
      reconnectInFlight = false;
    }
  }

  if (hasSerial && typeof navigator.serial.addEventListener === "function") {
    navigator.serial.addEventListener("disconnect", async (ev) => {
      if (serialPort && (!ev.target || ev.target === serialPort)) {
        const quiet = reconnectInFlight || provMode;
        appendLog(consoleLog, "[console] USB device disconnected", quiet ? "log-dim" : "log-err");
        if (!quiet) showToast("Serial device disconnected", "warn");
        if (quiet) {
          quietSerialLoss();
        } else {
          await teardownSerial();
          setConnState("disconnected", "no port");
        }
      }
    });
  }

  /* Manifest-driven Flasher handler */
  if (flashBtn) {
    flashBtn.addEventListener("click", async () => {
      if (!hasSerial || flashBusy) return;
      if (serialPort) {
        showToast("Disconnect the serial console before flashing", "warn", 3800);
        appendLog(flashLog, "[flash] console is currently connected — disconnect first", "log-err");
        return;
      }

      /* Web Serial requires requestPort() inside the transient user-activation
       * window (~5 s). Acquire the port FIRST, before any await, so manifest
       * fetches / firmware downloads / the esptool CDN import cannot burn the
       * activation budget and trigger "requestPort() requires user activation". */
      let port = null;
      try {
        port = await navigator.serial.requestPort();
      } catch (err) {
        if (err && err.name === "NotFoundError") {
          appendLog(flashLog, "[cancelled] port selection cancelled", "log-dim");
        } else {
          appendLog(flashLog, "[error] " + (err ? err.message : String(err)), "log-err");
          showToast("Could not open the serial port picker", "err", 4000);
        }
        return; /* fail fast: download nothing, leave the UI untouched */
      }

      flashBusy = true;
      flashBtn.disabled = true;
      if (connectBtn) connectBtn.disabled = true;
      if (autodetectBanner) autodetectBanner.hidden = true;
      setFlashProgress(0);
      setFlashStep("download", []);

      let transport = null;
      try {
        appendLog(flashLog, "[manifest] loading manifest for " + BOARDS[activeId].label + "...", "log-ev");
        let man = await loadManifest(activeId);
        let fileArray = await fetchManifestFiles(activeId, man);

        setFlashStep("connect", ["download"]);
        appendLog(flashLog, "[esptool] loading esptool-js 0.7.1...", "log-ev");
        const mod = await loadEsptoolModule();
        const Transport = mod.Transport || (mod.default && mod.default.Transport);
        const ESPLoader = mod.ESPLoader || (mod.default && mod.default.ESPLoader);
        if (!Transport || !ESPLoader) {
          throw new Error("esptool-js module missing Transport or ESPLoader");
        }

        transport = new Transport(port, true);
        const loader = new ESPLoader({
          transport,
          baudrate: 921600,
          terminal: {
            clean() {},
            writeLine(line) { appendLog(flashLog, String(line), "log-dim"); },
            write(chunk) {
              const s = String(chunk).trim();
              if (s) appendLog(flashLog, s, "log-dim");
            }
          }
        });

        await loader.main();

        const detected = (loader.chip && loader.chip.CHIP_NAME) || "";
        const detectedFamily = resolveChipFamily(detected);
        if (detectedFamily && CHIP_FAMILY[detectedFamily]) {
          const selectedFamily = BOARDS[activeId].chip;
          let targetId = activeId;
          if (detectedFamily !== selectedFamily) {
            targetId = detectedFamily === "ESP32-C3" && activeId === "esp32c3o"
              ? "esp32c3o"
              : CHIP_FAMILY[detectedFamily];
          }
          if (targetId !== activeId && BOARDS[targetId]) {
            const prevLabel = BOARDS[activeId].label;
            activeId = targetId;
            renderBoardSection(activeId);
            setConnBoard(BOARDS[activeId].label);
            const msg = "Selected " + prevLabel + ", detected " + detected + " — using " + BOARDS[activeId].label;
            appendLog(flashLog, "[autodetect] " + msg, "log-ev");
            if (autodetectBanner) {
              autodetectBanner.textContent = msg;
              autodetectBanner.hidden = false;
            }
            man = await loadManifest(activeId);
            fileArray = await fetchManifestFiles(activeId, man);
          }
        }

        setFlashStep("write", ["download", "connect"]);
        appendLog(flashLog, "[write] flashing " + fileArray.length + " partitions for " + BOARDS[activeId].label + "...", "log-ev");

        await loader.writeFlash({
          fileArray,
          flashSize: "keep",
          flashMode: "keep",
          flashFreq: "keep",
          eraseAll: false,
          compress: true,
          reportProgress(fileIndex, written, total) {
            const perFile = total > 0 ? written / total : 0;
            const overall = ((fileIndex + perFile) / fileArray.length) * 100;
            setFlashProgress(overall);
          }
        });

        setFlashStep("reset", ["download", "connect", "write"]);
        setFlashProgress(100);
        await loader.after("hard_reset");
        await transport.disconnect();
        transport = null;
        setFlashStep("", ["download", "connect", "write", "reset"]);
        setConnBoard(BOARDS[activeId].label);
        appendLog(flashLog, "[done] flash complete — hard reset issued", "log-ok");
        showToast("Flash complete! Opening serial console...", "ok", 3600);

        const consoleSec = $("#console");
        if (consoleSec) consoleSec.scrollIntoView({ behavior: reducedMotion ? "auto" : "smooth" });
        window.setTimeout(() => {
          reconnectAfterReboot();
        }, 1600);
      } catch (err) {
        if (err && err.name === "NotFoundError") {
          appendLog(flashLog, "[cancelled] serial port selection cancelled", "log-dim");
        } else {
          appendLog(flashLog, "[error] " + (err ? err.message : String(err)), "log-err");
          showToast("Flash failed — check log", "err", 4000);
        }
        if (transport) {
          try { await transport.disconnect(); } catch (_) {}
        }
      } finally {
        flashBusy = false;
        if (flashBtn) flashBtn.disabled = !hasSerial;
        if (connectBtn) connectBtn.disabled = !hasSerial || portOpen;
      }
    });
  }

  /* Console button bindings */
  if (connectBtn) connectBtn.addEventListener("click", () => { connectConsole(); });
  if (disconnectBtn) disconnectBtn.addEventListener("click", () => { disconnectConsole(); });
  if (cmdPing) cmdPing.addEventListener("click", () => { sendSerialCmd("PING").catch(() => {}); });
  if (cmdStats) cmdStats.addEventListener("click", () => { sendSerialCmd("STATS").catch(() => {}); });
  if (cmdWifiInfo) cmdWifiInfo.addEventListener("click", () => { sendSerialCmd("WIFI_GET").catch(() => {}); });
  if (clearLogBtn) clearLogBtn.addEventListener("click", () => { if (consoleLog) consoleLog.innerHTML = ""; });

  if (liveStatsToggle) {
    liveStatsToggle.addEventListener("click", () => {
      if (liveEnabled) {
        stopLivePoll();
      } else {
        if (!serialPort) {
          showToast("Connect serial console first", "warn");
          return;
        }
        startLivePoll();
      }
    });
  }

  if (cmdWifiClear) {
    cmdWifiClear.addEventListener("click", () => {
      if (!window.confirm("Clear saved Wi-Fi credentials and start esp-adblock-setup?")) return;
      sendSerialCmd("WIFI_CLEAR").catch(() => {});
    });
  }

  if (cmdReboot) {
    cmdReboot.addEventListener("click", async () => {
      if (!window.confirm("Reboot the board now?")) return;
      try {
        await sendSerialCmd("REBOOT");
      } catch (_) {}
      await disconnectConsole();
      reconnectAfterReboot();
    });
  }

  /* Token row (M6) */
  if (tokenGet) {
    tokenGet.addEventListener("click", () => {
      sendSerialCmd("TOKEN_GET").catch(() => {});
    });
  }

  if (tokenReveal && tokenInput) {
    tokenReveal.addEventListener("click", () => {
      const hidden = tokenInput.type === "password";
      tokenInput.type = hidden ? "text" : "password";
      tokenReveal.textContent = hidden ? "Hide" : "Reveal";
    });
  }

  if (tokenForm) {
    tokenForm.addEventListener("submit", async (ev) => {
      ev.preventDefault();
      const tok = tokenInput ? tokenInput.value : "";
      if (tok.length < 8 || tok.length > 64 || /[\r\n]/.test(tok)) {
        showToast("Token must be 8–64 characters with no newlines", "err");
        return;
      }
      try {
        await sendSerialCmd('TOKEN_SET "' + escapeQuoted(tok) + '"');
        await sendSerialCmd("TOKEN_GET", { silent: true }).catch(() => {});
        showToast("Upload token saved to NVS", "ok");
      } catch (_) {}
    });
  }

  /* Wi-Fi form */
  function isValidIpv4(ip) {
    const parts = ip.trim().split(".");
    if (parts.length !== 4) return false;
    return parts.every((seg) => {
      if (!/^\d{1,3}$/.test(seg)) return false;
      const n = Number(seg);
      return n >= 0 && n <= 255;
    });
  }

  if (wifiStatic && staticFields) {
    wifiStatic.addEventListener("change", () => {
      staticFields.hidden = !wifiStatic.checked;
    });
  }

  if (wifiForm) {
    wifiForm.addEventListener("submit", (ev) => {
      ev.preventDefault();
      const ssid = wifiSsid ? wifiSsid.value.trim() : "";
      const pass = wifiPass ? wifiPass.value : "";
      if (!ssid) {
        showToast("Enter a Wi-Fi SSID", "warn");
        return;
      }
      const qSsid = '"' + escapeQuoted(ssid) + '"';
      const qPass = '"' + escapeQuoted(pass) + '"';
      if (wifiStatic && wifiStatic.checked) {
        const ip = staticIp ? staticIp.value.trim() : "";
        const gw = staticGw ? staticGw.value.trim() : "";
        const mask = staticMask ? staticMask.value.trim() : "";
        if (!isValidIpv4(ip) || !isValidIpv4(gw) || !isValidIpv4(mask)) {
          showToast("Enter valid dotted-quad IPv4 values (0–255)", "err");
          return;
        }
        sendSerialCmd("WIFI_SET_STATIC " + qSsid + " " + qPass + " " + ip + " " + gw + " " + mask).catch(() => {});
      } else {
        sendSerialCmd("WIFI_SET " + qSsid + " " + qPass).catch(() => {});
      }
    });
  }

  if (rawCmdForm && rawCmdInput) {
    rawCmdForm.addEventListener("submit", (ev) => {
      ev.preventDefault();
      const cmd = rawCmdInput.value.trim();
      if (!cmd) return;
      rawCmdInput.value = "";
      sendSerialCmd(cmd).catch(() => {});
    });
  }

  /* Auto-update card bindings (M9b) */
  if (auCheckBtn) {
    auCheckBtn.addEventListener("click", () => {
      sendUpdateVerb("UPDATE_CHECK");
    });
  }
  if (auUpdateBtn) {
    auUpdateBtn.addEventListener("click", () => {
      if (!window.confirm("Download and install the latest standard blocklist now? DNS answers pause ~10–30 s while flash swaps; failures roll back automatically.")) return;
      sendUpdateVerb("UPDATE_NOW");
    });
  }
  if (auRollbackBtn) {
    auRollbackBtn.addEventListener("click", () => {
      if (!window.confirm("Restore the published previous blocklist (blocklist.prev.bin) on the board?")) return;
      sendUpdateVerb("LIST_ROLLBACK");
    });
  }
  syncAutoUpdateButtons();
  loadAvailableManifest();
})();
