/**
 * patches/mobile_bridge/scroll_top.js - floating Scroll-to-Top button for long conversations.
 *
 * Ports Desktop v2.40.0's floating scroll-to-top control in a thumb-friendly mobile form:
 * - Tracks the active vertical scroll container via capture-phase scroll events.
 * - Ignores short containers, code blocks, textareas, and narrow sidebars.
 * - Shows a compact theme-matched circular button when scrolled down >= 320px.
 * - Tapping smoothly returns to top: 0 (respecting prefers-reduced-motion).
 */
var scrollTopButton = null;
var scrollTopTarget = null;
var scrollTopLastY = 0;
var scrollTopHideTimer = 0;
var scrollTopInstalled = false;

function ensureScrollTopStyles() {
  if (!doc || doc.getElementById('ag-mb-scroll-top-styles')) return;
  var style = doc.createElement('style');
  style.id = 'ag-mb-scroll-top-styles';
  style.textContent = [
    '#ag-mb-scroll-top {',
    '  position: fixed;',
    '  right: max(14px, env(safe-area-inset-right));',
    '  bottom: max(92px, calc(env(safe-area-inset-bottom) + 78px));',
    '  z-index: 2147482990;',
    '  width: 40px; height: 40px;',
    '  border-radius: 999px;',
    '  border: 1px solid var(--border, rgba(148,163,184,0.32));',
    '  background: var(--background, rgba(15,23,42,0.92));',
    '  color: var(--foreground, #f8fafc);',
    '  box-shadow: 0 6px 20px rgba(0,0,0,0.28);',
    '  display: flex; align-items: center; justify-content: center;',
    '  padding: 0; cursor: pointer;',
    '  opacity: 0; pointer-events: none;',
    '  transform: translateY(8px) scale(0.94);',
    '  transition: opacity 0.16s ease, transform 0.16s ease;',
    '  -webkit-tap-highlight-color: transparent;',
    '}',
    '#ag-mb-scroll-top.ag-mb-visible {',
    '  opacity: 0.94; pointer-events: auto;',
    '  transform: translateY(0) scale(1);',
    '}',
    '#ag-mb-scroll-top:active { transform: translateY(1px) scale(0.95); }',
    '@media (prefers-reduced-motion: reduce) {',
    '  #ag-mb-scroll-top { transition: none; }',
    '}'
  ].join('\n');
  (doc.head || doc.documentElement).appendChild(style);
}

function getOrCreateScrollTopButton() {
  if (!doc || !doc.body) return null;
  if (scrollTopButton && scrollTopButton.isConnected) return scrollTopButton;
  ensureScrollTopStyles();
  var btn = doc.createElement('button');
  btn.id = 'ag-mb-scroll-top';
  btn.type = 'button';
  btn.setAttribute('data-ag-mobile-bridge', 'true');
  btn.setAttribute('aria-label', 'Scroll to top');
  btn.setAttribute('title', 'Scroll to top');
  btn.innerHTML = '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M12 19V5"/><path d="M5 12l7-7 7 7"/></svg>';
  btn.addEventListener('click', function (ev) {
    ev.preventDefault();
    ev.stopPropagation();
    scrollActiveConversationToTop();
  });
  doc.body.appendChild(btn);
  scrollTopButton = btn;
  return btn;
}

function isEligibleScrollContainer(el) {
  if (!el || el === doc) return false;
  if (isOwnBridgeElement(el)) return false;
  if (el === doc.documentElement || el === doc.body) {
    var rootScrollH = Math.max(
      (doc.documentElement && doc.documentElement.scrollHeight) || 0,
      (doc.body && doc.body.scrollHeight) || 0
    );
    var viewH = global.innerHeight || 0;
    return rootScrollH > viewH + 240;
  }
  var tag = (el.tagName || '').toUpperCase();
  if (tag === 'TEXTAREA' || tag === 'PRE' || tag === 'CODE' || tag === 'SELECT') return false;
  var clientH = el.clientHeight || 0;
  var scrollH = el.scrollHeight || 0;
  var clientW = el.clientWidth || 0;
  var viewW = global.innerWidth || 0;
  if (scrollH < clientH + 240 || clientH < 200) return false;
  // Ignore narrow sidebars/drawers on wider layouts.
  if (viewW > 480 && clientW > 0 && clientW < Math.min(280, viewW * 0.45)) return false;
  return true;
}

function getContainerScrollTop(el) {
  if (!el) return 0;
  if (el === doc || el === doc.documentElement || el === doc.body) {
    return global.scrollY || global.pageYOffset || (doc.documentElement && doc.documentElement.scrollTop) || 0;
  }
  return el.scrollTop || 0;
}

function setScrollTopVisible(visible) {
  var btn = scrollTopButton || (visible ? getOrCreateScrollTopButton() : null);
  if (!btn) return;
  if (visible) {
    btn.classList.add('ag-mb-visible');
  } else {
    btn.classList.remove('ag-mb-visible');
  }
}

function prefersReducedMotion() {
  try {
    return !!(global.matchMedia && global.matchMedia('(prefers-reduced-motion: reduce)').matches);
  } catch (_) {
    return false;
  }
}

function scrollActiveConversationToTop() {
  var target = scrollTopTarget;
  if (!target || !isEligibleScrollContainer(target)) {
    target = doc && (doc.scrollingElement || doc.documentElement || doc.body);
  }
  if (!target) return;
  var behavior = prefersReducedMotion() ? 'auto' : 'smooth';
  try {
    if (typeof target.scrollTo === 'function') {
      target.scrollTo({ top: 0, behavior: behavior });
    } else if (target === doc.documentElement || target === doc.body) {
      global.scrollTo(0, 0);
    } else {
      target.scrollTop = 0;
    }
  } catch (_) {
    try { target.scrollTop = 0; } catch (__) {}
  }
  scrollTopLastY = 0;
  setScrollTopVisible(false);
}

function onScrollCapture(ev) {
  var target = ev && ev.target;
  if (target === doc) {
    target = doc.scrollingElement || doc.documentElement || doc.body;
  }
  if (!isEligibleScrollContainer(target)) return;

  var y = getContainerScrollTop(target);
  if (scrollTopTarget !== target) {
    scrollTopTarget = target;
    scrollTopLastY = y;
  }

  var maxScroll = Math.max(0, (target.scrollHeight || 0) - (target.clientHeight || global.innerHeight || 0));
  var delta = y - scrollTopLastY;
  scrollTopLastY = y;

  if (y < 260 || maxScroll < 240) {
    setScrollTopVisible(false);
    return;
  }

  // Reveal when user scrolls up away from the bottom, or is well above the bottom.
  if (delta < -6 || (y >= 420 && y < maxScroll - 160)) {
    setScrollTopVisible(true);
    if (scrollTopHideTimer) clearTimeout(scrollTopHideTimer);
    scrollTopHideTimer = setTimeout(function () {
      scrollTopHideTimer = 0;
      if (getContainerScrollTop(scrollTopTarget) < 260) {
        setScrollTopVisible(false);
      }
    }, 4500);
  } else if (delta > 16 && y > maxScroll - 80) {
    setScrollTopVisible(false);
  }
}

function installScrollToTop() {
  if (!doc || scrollTopInstalled) return;
  scrollTopInstalled = true;
  doc.addEventListener('scroll', onScrollCapture, { capture: true, passive: true });
}
