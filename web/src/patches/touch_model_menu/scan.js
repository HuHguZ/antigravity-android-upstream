/**
 * patches/touch_model_menu/scan.js - debounced DOM scan for effort groups.
 */

// Trailing debounce: DOM mutates constantly while a reply streams. A rAF scan
// would run at screen refresh (60-120 Hz); coalesce to one pass.
var SCAN_DEBOUNCE_MS = 80;

function isPanelOpen() {
  try {
    return !!document.querySelector(CONFIG.panel);
  } catch (_) {
    return false;
  }
}

function hasEffortGroups() {
  try {
    return !!document.querySelector(CONFIG.effortGroup);
  } catch (_) {
    return false;
  }
}

function disconnectObserver() {
  if (state.observer) {
    try { state.observer.disconnect(); } catch (_) {}
  }
}

function scan() {
  if (!isPanelOpen() && !hasEffortGroups()) {
    state.groups = 0;
    disconnectObserver();
    return;
  }
  var groups = [];
  try {
    groups = document.querySelectorAll(CONFIG.effortGroup);
  } catch (_) {
    groups = [];
  }
  state.groups = groups.length;
  for (var i = 0; i < groups.length; i++) {
    var group = groups[i];
    var row = (group.closest && group.closest(CONFIG.menuItemRole)) || group.parentElement || group;
    registerRow(row);
  }
}

function scheduleScan() {
  if (state.scanTimer) clearTimeout(state.scanTimer);
  state.scanTimer = setTimeout(function () {
    state.scanTimer = 0;
    scan();
  }, SCAN_DEBOUNCE_MS);
}

function armPanelObserver() {
  var root = document.querySelector(CONFIG.root) || document.body || document.documentElement;
  if (window.MutationObserver && root) {
    if (!state.observer) {
      state.observer = new MutationObserver(scheduleScan);
    }
    try {
      state.observer.observe(root, { childList: true, subtree: true });
    } catch (_) {}
  }
  setTimeout(scan, 16);
  setTimeout(scan, 80);
  setTimeout(scan, 200);
}
