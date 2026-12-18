/**
 * patches/touch_model_menu/install.js - arm the observer on touch devices.
 */
function install() {
  if (state.installed) return;
  if (!document || !document.addEventListener) return;
  state.hasTouch = detectTouch();
  state.installed = true;

  if (!state.hasTouch) {
    console.log('[agTouchModelMenu] no touch input detected; patch is a no-op.');
    return;
  }

  var onInteract = function (ev) {
    var t = ev && ev.target;
    if (!t || !t.closest) return;
    if (t.closest(CONFIG.trigger) || t.closest(CONFIG.panel) || isPanelOpen()) {
      armPanelObserver();
    }
  };

  document.addEventListener('pointerdown', onInteract, { capture: true, passive: true });
  document.addEventListener('click', onInteract, { capture: true, passive: true });

  if (isPanelOpen() || hasEffortGroups()) {
    armPanelObserver();
    scan();
  }
  console.log('[agTouchModelMenu] active (on-demand, rows=' + state.rows + ').');
}
