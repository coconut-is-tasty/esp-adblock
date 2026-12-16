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

  /* Flasher elements */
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
  const rawCmdForm = $("#rawCmdForm");
  const rawCmdInput = $("#rawCmdInput");
  const tokenInput = $("#tokenInput");
  const tokenReveal = $("#tokenReveal");
  const tokenSave = $("#tokenSave");
  const tokenGet = $("#tokenGet");

  const stIp = $("#stIp");
  const stQueries = $("#stQueries");
  const stBlocked = $("#stBlocked");
  const stForwarded = $("#stForwarded");
  const stCached = $("#stCached");
  const stBlocklist = $("#stBlocklist");
  const stHeap = $("#stHeap");
  const stUptime = $("#stUptime");
  const stPsram = $("#stPsram");   /* optional tile; null-safe */

  if (!hasSerial) {
    if (flashBtn) flashBtn.disabled = true;
    if (connectBtn) connectBtn.disabled = true;
    if (noSerialFallback) noSerialFallback.hidden = false;
  }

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

  /* Per-board chip mapping (esptool-js CHIP_NAME -> board id). */
  const CHIP_TO_BOARD = {
    "ESP32-C5": "esp32c5",
    "ESP32": "esp32",
    "ESP32-C3": "esp32c3",
    "ESP32-C6": "esp32c6",
    "ESP32-S3": "esp32s3",
  };
  const BOARD_LABELS = {
    esp32c5: "XIAO ESP32-C5", esp32: "ESP32", esp32c3: "ESP32-C3",
    esp32c3o: "ESP32-C3 + OLED", esp32c6: "XIAO ESP32-C6", esp32s3: "ESP32-S3"
  };
  /* Currently-selected board (default: C5 to preserve the one-click flow). */
  let selectedBoard = "esp32c5";

  function detectBoardFromChip(name) {
    if (!name) return null;
    return CHIP_TO_BOARD[String(name).trim()] || null;
  }

  async function loadBoardManifest(boardId) {
    const res = await fetch("firmware/" + boardId + "/manifest.json", { cache: "no-store" });
    if (!res.ok) throw new Error("manifest for " + boardId + " HTTP " + res.status);
    return res.json();
  }

  async function loadBoardImages(boardId) {
    const manifest = await loadBoardManifest(boardId);
    const fileArray = [];
    for (let i = 0; i < manifest.flash_files.length; i += 1) {
      const img = manifest.flash_files[i];
      const path = "firmware/" + boardId + "/" + img.file;
      const res = await fetch(path, { cache: "no-store" });
      if (!res.ok) throw new Error("Failed to fetch " + path + " (HTTP " + res.status + ")");
      const buf = await res.arrayBuffer();
      fileArray.push({ address: parseInt(img.offset, 16), data: new Uint8Array(buf) });
      appendLog(flashLog, "[download] " + path + " @ " + img.offset + " (" + buf.byteLength + " B)", "log-dim");
    }
    return { manifest, fileArray };
  }

  /* ---- Board selector + per-board specs (M7) ---- */
  const BOARD_SPECS = {
    esp32c5: { label: "XIAO ESP32-C5", flash: "8 MB", psram: "8 MB", usb: "native USB",
      boot: "0x2000", cores: "1", oled: "no", hw: "shipping · tested",
      chip: "esp32c5", files: ["bootloader.bin","partitions.bin","boot_app0.bin","app.bin","blocklist.bin"] },
    esp32: { label: "ESP32 Dev Module", flash: "4 MB", psram: "none", usb: "UART bridge",
      boot: "0x1000", cores: "2", oled: "no", hw: "compiles + host-tested, needs hardware sign-off",
      chip: "esp32", files: ["bootloader.bin","partitions.bin","app.bin","blocklist.bin"] },
    esp32c3: { label: "ESP32-C3 SuperMini", flash: "4 MB", psram: "none", usb: "native USB",
      boot: "0x0", cores: "1", oled: "no", hw: "compiles + host-tested, needs hardware sign-off",
      chip: "esp32c3", files: ["bootloader.bin","partitions.bin","app.bin","blocklist.bin"] },
    esp32c3o: { label: "ESP32-C3 SuperMini + OLED", flash: "4 MB", psram: "none", usb: "native USB",
      boot: "0x0", cores: "1", oled: "yes (SSD1306 128x64)", hw: "compiles + host-tested, needs hardware sign-off",
      chip: "esp32c3", files: ["bootloader.bin","partitions.bin","app.bin","blocklist.bin"] },
    esp32c6: { label: "XIAO ESP32-C6", flash: "4 MB", psram: "none", usb: "native USB",
      boot: "0x0", cores: "1", oled: "no", hw: "compiles + host-tested, needs hardware sign-off",
      chip: "esp32c6", files: ["bootloader.bin","partitions.bin","app.bin","blocklist.bin"] },
    esp32s3: { label: "ESP32-S3 Dev Module", flash: "8 MB", psram: "8 MB", usb: "native USB",
      boot: "0x0", cores: "2", oled: "no", hw: "compiles + host-tested, needs hardware sign-off",
      chip: "esp32s3", files: ["bootloader.bin","partitions.bin","boot_app0.bin","app.bin","blocklist.bin"] },
  };

  function renderBoardSpecs(boardId) {
    const spec = BOARD_SPECS[boardId];
    const body = $("#boardSpecBody");
    if (body && spec) {
      body.innerHTML =
        '<tr><td>' + spec.flash + '</td><td>' + spec.psram + '</td><td>' + spec.usb +
        '</td><td><code>' + spec.boot + '</code></td><td>' + spec.cores + '</td><td>' + spec.oled +
        '</td><td>' + spec.hw + '</td></tr>';
    }
    const statusEl = $("#boardStatus");
    if (statusEl && spec) {
      statusEl.textContent = spec.label + " — " + spec.hw + ". Chip auto-detected on Connect.";
    }
  }

  function syncBoardSelector(boardId) {
    selectedBoard = boardId;
    const sel = $("#boardSelect");
    if (sel && sel.value !== boardId) sel.value = boardId;
    renderBoardSpecs(boardId);
    /* Update download links + manual command + offsets table for this board. */
    const spec = BOARD_SPECS[boardId];
    if (spec) {
      document.querySelectorAll("[data-dl]").forEach((a) => {
        const file = a.getAttribute("data-dl");
        const present = spec.files.includes(file);
        a.style.display = present ? "" : "none";
        const href = "firmware/" + boardId + "/" + file;
        a.setAttribute("href", href);
        const nameEl = a.querySelector("[data-dl-name]");
        if (nameEl) nameEl.textContent = href;
      });
      const cmd = $("#manualCmd");
      if (cmd) {
        const off = boardOffsets(boardId);
        let lines = ["esptool --chip " + spec.chip + " --baud 921600 write_flash -z \\"];
        spec.files.forEach((f, i) => {
          lines.push("  " + off[f].padEnd(8) + " firmware/" + boardId + "/" + f + (i < spec.files.length - 1 ? " \\" : ""));
        });
        cmd.textContent = lines.join("\n");
      }
      /* Per-board offsets table (bootloader/partitions/[boot_app0]/app/blocklist). */
      const tbody = $("#offsetTableBody");
      if (tbody) {
        const off = boardOffsets(boardId);
        const purpose = {
          "bootloader.bin": "Second-stage " + spec.chip.toUpperCase() + " bootloader",
          "partitions.bin": "Custom partition table (with blocks region)",
          "boot_app0.bin": "otadata selector pointing at app0",
          "app.bin": "ESP-Adblock firmware image",
          "blocklist.bin": (boardId === "esp32c5" || boardId === "esp32s3")
            ? "Binary hash set (87,677 domains)" : "Binary hash set (4 MB layout, ~303k capacity)"
        };
        tbody.innerHTML = spec.files.map((f) =>
          "<tr><td><code>" + f + "</code></td><td><code>" + off[f] +
          "</code></td><td>" + (f === "bootloader.bin" ? "~22 KB" : f === "app.bin" ? "~1 MB" :
            (f === "blocklist.bin" ? ((boardId === "esp32c5" || boardId === "esp32s3") ? "701 KB" : "2.3 MB slot") : "small")) +
          "</td><td>" + purpose[f] + "</td></tr>"
        ).join("");
      }
    }
  }

  /* Bootloader/partition/app/blocklist offsets per board (from build_matrix.py CSVs). */
  function boardOffsets(boardId) {
    const spec = BOARD_SPECS[boardId];
    const blocks = (boardId === "esp32c5" || boardId === "esp32s3") ? "0x210000" : "0x1B0000";
    return {
      "bootloader.bin": spec.boot, "partitions.bin": "0x8000",
      "boot_app0.bin": "0xE000", "app.bin": "0x10000", "blocklist.bin": blocks
    };
  }

  const boardSelectEl = $("#boardSelect");
  if (boardSelectEl) {
    boardSelectEl.addEventListener("change", () => syncBoardSelector(boardSelectEl.value));
    syncBoardSelector(boardSelectEl.value || "esp32c5");
  }

  const FLASH_IMAGES = [
    { path: "firmware/bootloader.bin", address: 0x2000 },
    { path: "firmware/partitions.bin", address: 0x8000 },
    { path: "firmware/boot_app0.bin", address: 0xE000 },
    { path: "firmware/app.bin", address: 0x10000 },
    { path: "firmware/blocklist.bin", address: 0x210000 }
  ];

  let flashBusy = false;

  /* Serial Console State — single owner.
   * One module-level owner: serialPort, conReader, conWriter, conActive, conBuf, pendingQueue.
   * Exactly one read loop and ONE writer per session; both released in teardown(). */
  let serialPort = null;
  let conReader = null;
  let conWriter = null;   /* acquired once in openConsole, reused for every send */
  let conActive = false;
  let conBuf = "";
  let conLive = false;    /* true once we've seen real app output (banner or any OK/ERR/EVENT) */
  let liveArmed = false;  /* true once consoleOnReady() has run for this session */
  let livePollTimer = 0;
  let liveEnabled = false;
  const pendingQueue = [];
  let esptoolTransport = null; /* active esptool-js Transport, if a flash is in progress */

  function setConnState(state, portText) {
    if (connDot) {
      connDot.classList.remove("connected", "err");
      if (state === "connected") connDot.classList.add("connected");
      if (state === "err") connDot.classList.add("err");
    }
    if (connLabel) {
      if (state === "connected") connLabel.textContent = "Connected";
      else if (state === "err") connLabel.textContent = "Connection error";
      else connLabel.textContent = "Disconnected";
    }
    if (connPort && typeof portText === "string") {
      connPort.textContent = portText;
    }
    if (connectBtn) connectBtn.disabled = !hasSerial || state === "connected";
    if (disconnectBtn) disconnectBtn.disabled = state !== "connected";
  }

  function parseKvPairs(str) {
    const out = {};
    const re = /([a-zA-Z0-9_]+)=(?:"((?:\\.|[^"\\])*)"|(\S+))/g;
    let m;
    while ((m = re.exec(str)) !== null) {
      const key = m[1];
      const val = m[2] !== undefined
        ? m[2].replace(/\\"/g, '"').replace(/\\\\/g, "\\")
        : m[3];
      out[key] = val;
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

  function fmtInt(n) {
    const v = Number(n);
    if (!Number.isFinite(v)) return String(n);
    return v.toLocaleString("en-US");
  }
  function fmtBytes(n) {
    const v = Number(n);
    if (!Number.isFinite(v)) return String(n) + " B";
    if (v >= 1048576) return (v / 1048576).toFixed(2) + " MB";
    if (v >= 1024) return (v / 1024).toFixed(1) + " KB";
    return Math.round(v) + " B";
  }

  /* Map EVERY key present in a STATS payload to its tile. Unknown keys ignored.
   * Once a STATS line is parsed, no tile is left as "—". */
  function setStats(o) {
    if (o.queries !== undefined && stQueries) stQueries.textContent = fmtInt(o.queries);
    if (o.blocked !== undefined && stBlocked) stBlocked.textContent = fmtInt(o.blocked);
    if (o.forwarded !== undefined && stForwarded) stForwarded.textContent = fmtInt(o.forwarded);
    if (o.cached !== undefined && stCached) stCached.textContent = fmtInt(o.cached);
    if (o.blocklist !== undefined && stBlocklist) stBlocklist.textContent = fmtInt(o.blocklist);
    if (o.heap_free !== undefined && stHeap) stHeap.textContent = fmtBytes(o.heap_free);
    if (o.psram_free !== undefined && stPsram) stPsram.textContent = fmtBytes(o.psram_free);
    if (o.uptime_ms !== undefined && stUptime) stUptime.textContent = formatUptime(o.uptime_ms);
    if (o.ip !== undefined && stIp) stIp.textContent = o.ip;
  }

  function applyStatsPayload(payload) {
    setStats(parseKvPairs(payload));
  }

  function applyWifiPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.ip && stIp) stIp.textContent = kv.ip;
    if (kv.ssid !== undefined && wifiSsid && !wifiSsid.matches(":focus")) {
      wifiSsid.value = kv.ssid;
    }
    if (kv.mode && connPort) {
      connPort.textContent = kv.mode + (kv.ip ? " · " + kv.ip : "");
    }
  }

  /* TOKEN_GET response: OK token="<t>" */
  function applyTokenPayload(payload) {
    const kv = parseKvPairs(payload);
    if (kv.token !== undefined && tokenInput) {
      tokenInput.value = kv.token;
      if (tokenInput.type === "password") {
        /* show briefly that it loaded */
        showToast("Upload token loaded", "ok", 1800);
      }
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

  function handleSerialLine(rawLine) {
    const line = rawLine.replace(/\r$/, "");
    if (!line) return;

    /* ---- benign boot noise: render dim/info, never as a red error ---- */
    if (line.includes("MSPI Timing: Failed to allocate dummy cacheline") ||
        line.includes("esp_core_dump_flash: No core dump partition found")) {
      appendLog(consoleLog, line, "log-dim");
      return;
    }

    /* ---- esptool ROM stub output ("load:..." / "entry 0x...") = not the app yet ---- */
    if (line.startsWith("load:") || line.startsWith("entry ") ||
        line.startsWith("esptool") || line.includes("Writing at 0x")) {
      appendLog(consoleLog, line, "log-dim");
      return;   /* do NOT mark the session live; keep waiting for the app */
    }

    /* ---- app banner marks the app as live ---- */
    if (line.includes("=== esp-adblock")) {
      appendLog(consoleLog, line, "log-ev");
      markLive();
      return;
    }

    if (line.startsWith("OK ")) {
      markLive();
      const body = line.slice(3).trim();
      /* Pending queue is ONLY for echo/timeout bookkeeping; it never decides
       * which tile updates. Content-route on the response body itself. */
      const p = pendingQueue.shift();
      const silent = p && p.silent;

      if (body.includes("queries=") && body.includes("blocked=")) {
        setStats(parseKvPairs(body));
      } else if (body.includes("token=")) {
        applyTokenPayload(body);
      } else if (body.includes("ssid=") || body === "none") {
        applyWifiPayload(body);
      } else if (body === "pong") {
        /* link ok — nothing to render */
      }
      if (p && typeof p.resolve === "function") p.resolve(body);
      if (!silent) appendLog(consoleLog, line, "log-ok");
      return;
    }

    if (line.startsWith("ERR ")) {
      markLive();
      const errBody = line.slice(4);
      /* Prefer a non-silent pending entry; else FIFO. */
      let idx = pendingQueue.findIndex((x) => !x.silent);
      if (idx < 0) idx = 0;
      const entry = idx < pendingQueue.length ? pendingQueue.splice(idx, 1)[0] : null;
      appendLog(consoleLog, line, "log-err");
      showToast("Serial error: " + errBody, "err", 4000);
      if (entry) entry.reject(new Error(errBody));
      return;
    }

    if (line.startsWith("EVENT ")) {
      markLive();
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
        if (kv.ip && stIp) stIp.textContent = kv.ip;
        showToast("Provisioning saved", "ok", 2800);
      }
      return;
    }

    appendLog(consoleLog, line, "log-dim");
  }

  function sendSerialCmd(cmd, opts = {}) {
    const silent = Boolean(opts.silent);
    const verb = cmd.trim().split(/\s+/)[0].toUpperCase();
    if (!conActive || !serialPort || !conWriter) {
      if (!silent) showToast("Connect the serial console first", "warn");
      return Promise.reject(new Error("not_connected"));
    }
    sweepStalePending();
    if (!silent) {
      appendLog(consoleLog, "› " + cmd, "log-tx");
    }
    const encoder = new TextEncoder();

    const makePending = () => new Promise((resolve, reject) => {
      pendingQueue.push({ verb, silent, ts: Date.now(), resolve, reject });
    });
    const dropPending = (p) => {
      const idx = pendingQueue.findIndex((x) => x.resolve === p.resolve);
      if (idx >= 0) pendingQueue.splice(idx, 1);
    };

    /* Single-writer discipline: reuse the ONE writer acquired at openConsole.
     * If it was somehow lost/locked, recover ONCE via teardown + reopen.
     * The returned promise resolves when the device's OK/ERR reply arrives. */
    const writeAndWait = (pending) =>
      conWriter.write(encoder.encode(cmd + "\n")).then(() => pending);

    const firstPending = makePending();
    return writeAndWait(firstPending).catch((err) => {
      const msg = err && err.message ? err.message : String(err);
      if (/already locked|locked/i.test(msg)) {
        appendLog(consoleLog, "[console] writer locked — recovering (reopen)", "log-wr");
        dropPending(firstPending);
        firstPending.catch(() => {});
        const port = serialPort;
        return teardown()
          .then(() => (port ? openConsole(port) : Promise.reject(new Error("no port"))))
          .then(() => {
            if (!conWriter) throw new Error("reopen failed");
            const p2 = makePending();
            return writeAndWait(p2);
          });
      }
      appendLog(consoleLog, "[console] write error: " + msg, "log-err");
      dropPending(firstPending);
      firstPending.catch(() => {});
      throw err;
    });
  }

  function stopLivePoll() {
    liveEnabled = false;
    if (livePollTimer) {
      window.clearInterval(livePollTimer);
      livePollTimer = 0;
    }
    if (liveStatsToggle) liveStatsToggle.setAttribute("aria-pressed", "false");
  }

  /* Live 2s STATS refresh. Default ON once the app is ready; reflects the
   * "Live stats" toggle. Guarantees tiles fill even if the first STATS was lost. */
  function startLivePoll() {
    if (livePollTimer) {
      window.clearInterval(livePollTimer);
      livePollTimer = 0;
    }
    liveEnabled = true;
    if (liveStatsToggle) liveStatsToggle.setAttribute("aria-pressed", "true");
    livePollTimer = window.setInterval(() => {
      if (!conActive) return;
      sweepStalePending();
      sendSerialCmd("STATS", { silent: true }).catch(() => {});
    }, 2000);
  }

  /* Called when the M5 app is confirmed live (first banner, or after the
   * reset-nudge). Clears any stale pending entries and re-sends the three
   * bootstrap commands so ones lost in the stub are retried, then arms the
   * 2s STATS refresh. Runs once per session. */
  function consoleOnReady() {
    if (!conActive || liveArmed) return;
    liveArmed = true;
    while (pendingQueue.length > 0) {
      const item = pendingQueue.shift();
      try { if (item && typeof item.reject === "function") item.reject(new Error("stale")); } catch (_) {}
    }
    sendSerialCmd("PING", { silent: true }).catch(() => {});
    sendSerialCmd("STATS", { silent: true }).catch(() => {});
    sendSerialCmd("WIFI_GET", { silent: true }).catch(() => {});
    if (!liveEnabled) startLivePoll();
  }

  /* Mark the session live and arm the bootstrap/live-refresh once. */
  function markLive() {
    conLive = true;
    consoleOnReady();
  }

  /* Release any reader/writer, close the port, clear all state. */
  async function teardown() {
    stopLivePoll();
    conActive = false;
    conLive = false;
    liveArmed = false;
    try {
      if (conReader) {
        await conReader.cancel().catch(() => {});
        try { conReader.releaseLock(); } catch (_) {}
      }
    } catch (_) {}
    conReader = null;
    /* Release the single session writer. */
    if (conWriter) {
      try { conWriter.releaseLock(); } catch (_) {}
    }
    conWriter = null;
    while (pendingQueue.length > 0) {
      const item = pendingQueue.shift();
      try { if (item && typeof item.reject === "function") item.reject(new Error("disconnected")); } catch (_) {}
    }
    const p = serialPort;
    serialPort = null;
    conBuf = "";
    if (p) {
      try { await p.close(); } catch (_) {}
    }
  }

  /* Pulse DTR/RTS to nudge the chip out of the ROM loader into the app. */
  async function hardResetViaSignals() {
    try {
      await serialPort.setSignals({ dataTerminalReady: false, requestToSend: true });
      await new Promise((r) => window.setTimeout(r, 120));
      await serialPort.setSignals({ dataTerminalReady: false, requestToSend: false });
    } catch (err) {
      appendLog(consoleLog, "[console] reset signals failed: " + (err && err.message ? err.message : String(err)), "log-err");
    }
  }

  /* Exactly one read loop. Retries on unexpected exit while still active. */
  async function consoleReadLoop() {
    while (conActive && serialPort && serialPort.readable) {
      let reader;
      try {
        reader = serialPort.readable.getReader();
        conReader = reader;
        const decoder = new TextDecoder();
        while (conActive) {
          const { value, done } = await reader.read();
          if (done) break;
          if (value && value.length) {
            conBuf += decoder.decode(value, { stream: true });
            let nl;
            while ((nl = conBuf.indexOf("\n")) >= 0) {
              const line = conBuf.slice(0, nl).replace(/\r$/, "");
              conBuf = conBuf.slice(nl + 1);
              handleSerialLine(line);
            }
          }
        }
      } catch (err) {
        if (conActive) {
          appendLog(consoleLog, "[console] read error: " + (err && err.message ? err.message : String(err)), "log-err");
        }
      } finally {
        try { if (reader) reader.releaseLock(); } catch (_) {}
        if (conReader === reader) conReader = null;
      }
      if (conActive) {
        await new Promise((r) => window.setTimeout(r, 120));
      }
    }
  }

  /* Probe for the app: wait for the M5 banner or ~1.2s, then PING up to 3 times.
   * Recognises esptool stub output as "not app yet" and keeps waiting. */
  function startAppProbe(mySession) {
    const isCurrent = () => conActive && serialPort && mySession === probeToken;
    let pingAttempts = 0;

    const tryPing = () => {
      if (!isCurrent()) return;
      pingAttempts += 1;
      sendSerialCmd("PING", { silent: true }).catch(() => {
        /* probe ping: failure is handled by the retry loop */
      });
    };

    /* Wait for banner OR 1.2s, whichever comes first. */
    const waitBannerOrTimer = () => {
      if (!isCurrent()) return;
      if (conLive) { tryPing(); return; }        /* banner already seen */
      let waited = 0;
      const tick = () => {
        if (!isCurrent()) return;
        if (conLive) { tryPing(); return; }
        waited += 100;
        if (waited >= 1200) { tryPing(); return; }
        window.setTimeout(tick, 100);
      };
      window.setTimeout(tick, 100);
    };

    const afterPing = () => {
      window.setTimeout(() => {
        if (!isCurrent()) return;
        if (conLive) return;                      /* app replied or banner seen */
        if (pingAttempts < 3) { tryPing(); afterPing(); return; }
        /* all 3 attempts silent — trigger the reset nudge, then re-probe. */
        appendLog(consoleLog, "[console] no reply — resetting chip into app", "log-wr");
        hardResetViaSignals();
        window.setTimeout(() => {
          if (!isCurrent()) return;
          if (conLive) return;
          /* reset-nudge completed: re-probe + re-send bootstrap commands */
          consoleOnReady();
          window.setTimeout(() => {
            if (!isCurrent()) return;
            if (!conLive) {
              appendLog(consoleLog, "[console] no data — press RESET or re-plug, then Connect", "log-err");
              setConnState("err", "no data");
            }
          }, 1400);
        }, 600);
      }, 700);
    };

    waitBannerOrTimer();
    afterPing();
  }

  let probeToken = 0;

  /* Open the console on `port` (already selected). Awaits teardown first. */
  async function openConsole(port) {
    /* 1) Make sure any lingering esptool-js transport is fully gone (no stale locks). */
    if (esptoolTransport) {
      try { await esptoolTransport.disconnect(); } catch (_) {}
      esptoolTransport = null;
    }
    /* 2) Release our own reader/writer and close any open port. */
    await teardown();
    serialPort = port;
    try {
      await serialPort.open({ baudRate: 115200 });
    } catch (err) {
      appendLog(consoleLog, "[console] open failed: " + (err && err.message ? err.message : String(err)), "log-err");
      serialPort = null;
      setConnState("err", "open failed");
      return false;
    }
    /* Put the line in run mode (not the bootloader strap). */
    try { await serialPort.setSignals({ dataTerminalReady: false, requestToSend: false }); } catch (_) {}
    /* Acquire exactly ONE writer for the whole session (reused by every send). */
    try {
      conWriter = serialPort.writable.getWriter();
    } catch (err) {
      appendLog(consoleLog, "[console] writer failed: " + (err && err.message ? err.message : String(err)), "log-err");
      conWriter = null;
      try { await serialPort.close(); } catch (_) {}
      serialPort = null;
      setConnState("err", "writer failed");
      return false;
    }
    conActive = true;
    conLive = false;
    conBuf = "";
    probeToken += 1;
    const mySession = probeToken;
    setConnState("connected", "115200 baud");
    appendLog(consoleLog, "[console] opened at 115200 baud", "log-ev");

    consoleReadLoop();
    startAppProbe(mySession);
    return true;
  }

  async function disconnectConsole() {
    await teardown();
    setConnState("disconnected", "no port");
  }

  async function connectConsole(existingPort = null) {
    if (!hasSerial) {
      showToast("Web Serial is not available in this browser", "warn");
      return false;
    }
    try {
      const port = existingPort || await navigator.serial.requestPort();
      return await openConsole(port);
    } catch (err) {
      if (err && err.name === "NotFoundError") {
        appendLog(consoleLog, "[console] port selection cancelled", "log-dim");
      } else {
        appendLog(consoleLog, "[console] connect failed: " + (err ? err.message : String(err)), "log-err");
        setConnState("err", "error");
      }
      return false;
    }
  }

  /* Reacquire the port after a flash/reset: the USB-Serial/JTAG re-enumerates. */
  async function reconnectAfterReboot(retries = 8, intervalMs = 1200) {
    if (!hasSerial || typeof navigator.serial.getPorts !== "function") return;
    for (let attempt = 0; attempt < retries; attempt += 1) {
      await new Promise((r) => window.setTimeout(r, attempt === 0 ? 900 : intervalMs));
      if (conActive) return;
      try {
        const ports = await navigator.serial.getPorts();
        if (ports && ports.length > 0) {
          const ok = await openConsole(ports[ports.length - 1]);
          if (ok) {
            showToast("Reconnected after reboot", "ok");
            return;
          }
        }
      } catch (_) {}
    }
    appendLog(consoleLog, "[console] click Connect to pick the port", "log-wr");
  }

  /* Post-flash handoff: fully release esptool locks, wait for re-enumeration,
   * then open the console on the freshly-enumerated port. */
  async function handoffAfterFlash(transport) {
    try { if (transport) await transport.disconnect(); } catch (_) {}
    try { await teardown(); } catch (_) {}
    await new Promise((r) => window.setTimeout(r, 900));
    await reconnectAfterReboot(6, 1200);
  }

  if (hasSerial && typeof navigator.serial.addEventListener === "function") {
    navigator.serial.addEventListener("disconnect", (ev) => {
      if (serialPort && (!ev.target || ev.target === serialPort)) {
        appendLog(consoleLog, "[console] USB device disconnected", "log-err");
        showToast("Serial device disconnected", "warn");
        teardown().then(() => setConnState("disconnected", "device lost"));
      }
    });
  }

  /* Flasher handler */
  if (flashBtn) {
    flashBtn.addEventListener("click", async () => {
      if (!hasSerial || flashBusy) return;
      /* If the console owns the port, release it cleanly (single owner) before flashing. */
      if (serialPort || conActive) {
        appendLog(flashLog, "[flash] releasing serial console port…", "log-dim");
        await teardown();
        setConnState("disconnected", "no port");
      }

      flashBusy = true;
      flashBtn.disabled = true;
      if (connectBtn) connectBtn.disabled = true;
      setFlashProgress(0);
      setFlashStep("download", []);

      let transport = null;
      try {
        appendLog(flashLog, "[esptool] loading esptool-js 0.7.1...", "log-ev");
        const mod = await loadEsptoolModule();
        const Transport = mod.Transport || (mod.default && mod.default.Transport);
        const ESPLoader = mod.ESPLoader || (mod.default && mod.default.ESPLoader);
        if (!Transport || !ESPLoader) {
          throw new Error("esptool-js module missing Transport or ESPLoader");
        }

        setFlashStep("connect", []);
        const port = await navigator.serial.requestPort();
        transport = new Transport(port, true);
        esptoolTransport = transport;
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
        /* Chip autodetect: flash what the chip actually is, swapping the manifest
         * if the user selected a different board. */
        let boardId = selectedBoard;
        try {
          const chipName = loader.chip && loader.chip.CHIP_NAME ? loader.chip.CHIP_NAME : "";
          const detected = detectBoardFromChip(chipName);
          appendLog(flashLog, "[detect] chip: " + (chipName || "?") + " -> " + (detected || "unknown"), "log-ev");
          if (detected && detected !== boardId) {
            appendLog(flashLog, "[detect] selected " + BOARD_LABELS[boardId] + ", detected " +
              BOARD_LABELS[detected] + " — using " + BOARD_LABELS[detected], "log-ev");
            showToast("Selected " + BOARD_LABELS[boardId] + ", detected " + BOARD_LABELS[detected] +
              " — using " + BOARD_LABELS[detected], "warn", 4200);
            boardId = detected;
            syncBoardSelector(boardId);
          }
        } catch (_) {}

        setFlashStep("download", ["connect"]);
        appendLog(flashLog, "[download] fetching " + BOARD_LABELS[boardId] + " firmware images...", "log-ev");
        const { fileArray } = await loadBoardImages(boardId);

        setFlashStep("write", ["download", "connect"]);
        appendLog(flashLog, "[write] flashing " + fileArray.length + " partitions...", "log-ev");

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
        setFlashStep("", ["download", "connect", "write", "reset"]);
        appendLog(flashLog, "[done] flash complete — hard reset issued", "log-ok");
        showToast("Flash complete! Opening serial console...", "ok", 3600);

        const consoleSec = $("#console");
        if (consoleSec) consoleSec.scrollIntoView({ behavior: reducedMotion ? "auto" : "smooth" });

        /* Fully release esptool locks, wait for USB re-enumeration, then reconnect. */
        await handoffAfterFlash(transport);
        transport = null;
        esptoolTransport = null;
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
        esptoolTransport = null;
      } finally {
        flashBusy = false;
        if (flashBtn) flashBtn.disabled = !hasSerial;
        if (connectBtn) connectBtn.disabled = !hasSerial || Boolean(serialPort);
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
        if (!conActive) {
          showToast("Connect serial console first", "warn");
          return;
        }
        startLivePoll();
        sendSerialCmd("STATS", { silent: true }).catch(() => {});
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
      if (!window.confirm("Reboot the ESP32-C5 now?")) return;
      try {
        await sendSerialCmd("REBOOT");
      } catch (_) {}
      await disconnectConsole();
      reconnectAfterReboot();
    });
  }

  /* Wi-Fi form */
  function escapeQuoted(val) {
    return val.replace(/\\/g, "\\\\").replace(/"/g, '\\"');
  }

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

  /* Upload token row: masked value + Reveal + Load + Save (TOKEN_GET / TOKEN_SET) */
  if (tokenReveal && tokenInput) {
    tokenReveal.addEventListener("click", () => {
      const showing = tokenInput.type === "text";
      tokenInput.type = showing ? "password" : "text";
      tokenReveal.textContent = showing ? "Reveal" : "Hide";
      tokenReveal.setAttribute("aria-pressed", showing ? "false" : "true");
    });
  }
  if (tokenGet) {
    tokenGet.addEventListener("click", () => { sendSerialCmd("TOKEN_GET").catch(() => {}); });
  }
  if (tokenSave && tokenInput) {
    tokenSave.addEventListener("click", () => {
      const t = tokenInput.value.trim();
      if (t.length < 8 || t.length > 64) {
        showToast("Token must be 8–64 characters", "err");
        return;
      }
      sendSerialCmd('TOKEN_SET "' + escapeQuoted(t) + '"').catch(() => {});
    });
  }
})();