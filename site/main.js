/* A/B demo players.
 *
 * Each .demo carries data-a (the dry DI) and data-b (Wave Lab), two renders of
 * one take. Both are decoded and started TOGETHER on the same clock, and A/B
 * only moves two gains, so switching never jumps in the take -- what changes
 * is the amp and nothing else. One demo plays at a time.
 *
 * A demo whose files are not on the server yet shows as "recording in
 * progress" instead of a player that would fail when pressed.
 */
(() => {
  const ICON_PLAY  = '<svg viewBox="0 0 16 16"><path d="M4 2.5v11l9-5.5z"/></svg>';
  const ICON_PAUSE = '<svg viewBox="0 0 16 16"><path d="M3.5 2.5h3v11h-3zM9.5 2.5h3v11h-3z"/></svg>';
  const FADE = 0.012;   /* seconds: short enough to be instant, long enough not to click */

  let ctx = null;
  let current = null;   /* the demo that is playing */

  const fmt = (t) => {
    t = Math.max(0, Math.floor(t));
    return Math.floor(t / 60) + ":" + String(t % 60).padStart(2, "0");
  };

  function build(el) {
    const p = document.createElement("div");
    p.className = "player";
    p.innerHTML =
      '<button class="play" aria-label="Play">' + ICON_PLAY + "</button>" +
      '<div class="ab" role="group" aria-label="Compare">' +
        '<button aria-pressed="false" title="The dry DI">A&nbsp;DI</button>' +
        '<button aria-pressed="true" title="Through Wave Lab">B&nbsp;Amp</button>' +
      "</div>" +
      '<div class="track" role="slider" aria-label="Position" tabindex="0"><i></i></div>' +
      '<span class="time">0:00</span>';
    el.appendChild(p);
    const soon = document.createElement("p");
    soon.className = "soon";
    soon.textContent = "Recording in progress.";
    el.appendChild(soon);

    const d = {
      el, a: el.dataset.a, b: el.dataset.b,
      play: p.querySelector(".play"),
      abA: p.querySelectorAll(".ab button")[0],
      abB: p.querySelectorAll(".ab button")[1],
      track: p.querySelector(".track"), bar: p.querySelector(".track i"),
      time: p.querySelector(".time"),
      buf: null, src: [], gain: null, startedAt: 0, offset: 0, wet: true, raf: 0,
    };

    d.play.addEventListener("click", () => (current === d ? pause(d) : start(d)));
    d.abA.addEventListener("click", () => setWet(d, false));
    d.abB.addEventListener("click", () => setWet(d, true));
    d.track.addEventListener("click", (e) => {
      if (!d.buf) return;
      const r = d.track.getBoundingClientRect();
      seek(d, ((e.clientX - r.left) / r.width) * d.buf[0].duration);
    });
    d.track.addEventListener("keydown", (e) => {
      if (!d.buf) return;
      const step = e.key === "ArrowRight" ? 5 : e.key === "ArrowLeft" ? -5 : 0;
      if (step) { e.preventDefault(); seek(d, pos(d) + step); }
    });

    /* Present, or still to be recorded? */
    Promise.all([d.a, d.b].map((u) => fetch(u, { method: "HEAD" }).then((r) => r.ok).catch(() => false)))
      .then((ok) => { if (!ok.every(Boolean)) el.classList.add("missing"); });
    return d;
  }

  async function load(d) {
    if (d.buf) return d.buf;
    ctx = ctx || new (window.AudioContext || window.webkitAudioContext)();
    const get = (u) => fetch(u).then((r) => r.arrayBuffer()).then((b) => ctx.decodeAudioData(b));
    d.buf = await Promise.all([get(d.a), get(d.b)]);
    return d.buf;
  }

  function pos(d) {
    if (current !== d) return d.offset;
    return Math.min(d.offset + ctx.currentTime - d.startedAt, d.buf[0].duration);
  }

  async function start(d) {
    if (current && current !== d) pause(current);
    d.play.disabled = true;
    try { await load(d); } catch (e) { d.el.classList.add("missing"); d.play.disabled = false; return; }
    if (ctx.state === "suspended") await ctx.resume();
    if (d.offset >= d.buf[0].duration - 0.05) d.offset = 0;

    const t = ctx.currentTime + 0.03;
    d.gain = [ctx.createGain(), ctx.createGain()];
    d.gain[0].gain.value = d.wet ? 0 : 1;
    d.gain[1].gain.value = d.wet ? 1 : 0;
    d.src = d.buf.map((b, i) => {
      const s = ctx.createBufferSource();
      s.buffer = b;
      s.connect(d.gain[i]).connect(ctx.destination);
      s.start(t, d.offset);
      return s;
    });
    d.src[1].onended = () => { if (current === d && pos(d) >= d.buf[0].duration - 0.05) { pause(d); d.offset = 0; tick(d); } };
    d.startedAt = t;
    current = d;
    d.el.classList.add("playing");
    d.play.innerHTML = ICON_PAUSE; d.play.setAttribute("aria-label", "Pause");
    d.play.disabled = false;
    const loop = () => { tick(d); d.raf = requestAnimationFrame(loop); };
    loop();
  }

  function stopSources(d) {
    d.src.forEach((s) => { s.onended = null; try { s.stop(); } catch (e) {} });
    d.src = [];
  }

  function pause(d) {
    if (current !== d) return;
    d.offset = pos(d);
    stopSources(d);
    cancelAnimationFrame(d.raf);
    current = null;
    d.el.classList.remove("playing");
    d.play.innerHTML = ICON_PLAY; d.play.setAttribute("aria-label", "Play");
    tick(d);
  }

  function seek(d, t) {
    t = Math.max(0, Math.min(t, d.buf[0].duration - 0.05));
    if (current === d) { pause(d); d.offset = t; start(d); }
    else { d.offset = t; tick(d); }
  }

  function setWet(d, wet) {
    d.wet = wet;
    d.abA.setAttribute("aria-pressed", String(!wet));
    d.abB.setAttribute("aria-pressed", String(wet));
    if (current === d && d.gain) {
      const t = ctx.currentTime;
      d.gain[0].gain.setTargetAtTime(wet ? 0 : 1, t, FADE / 3);
      d.gain[1].gain.setTargetAtTime(wet ? 1 : 0, t, FADE / 3);
    }
  }

  function tick(d) {
    if (!d.buf) return;
    const p = pos(d), dur = d.buf[0].duration;
    d.bar.style.width = (100 * p / dur) + "%";
    d.time.textContent = fmt(p);
  }

  document.querySelectorAll(".demo").forEach(build);
})();
