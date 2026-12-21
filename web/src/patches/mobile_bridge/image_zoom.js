/**
 * patches/mobile_bridge/image_zoom.js - touch pinch-zoom & double-tap zoom for lightbox images.
 *
 * Ports Desktop v2.42.0's image lightbox zoom + touch-zoom fix for Android WebView:
 * - Only activates on images inside modal/dialog/lightbox overlays.
 * - Supports 2-finger pinch zoom (1x–4x), 1-finger pan while zoomed, and double-tap toggle (1x <-> 2.2x).
 * - Calls preventDefault() only during active pinch/zoomed pan so full-window WebView zoom
 *   and accidental long-press context menus are avoided.
 */
var imageZoomInstalled = false;
var imageZoomState = {
  img: null,
  scale: 1,
  tx: 0,
  ty: 0,
  pinchStartDist: 0,
  pinchStartScale: 1,
  panStartX: 0,
  panStartY: 0,
  panStartTx: 0,
  panStartTy: 0,
  lastTapTime: 0,
  lastTapImg: null,
  mode: 'none'
};

var MIN_IMAGE_ZOOM = 1;
var MAX_IMAGE_ZOOM = 4;
var DOUBLE_TAP_ZOOM = 2.2;
var DOUBLE_TAP_MS = 300;

function isLightboxImage(el) {
  if (!el || (el.tagName || '').toUpperCase() !== 'IMG') return false;
  if (isOwnBridgeElement(el)) return false;
  if (typeof el.closest !== 'function') return false;
  try {
    return !!el.closest('[role="dialog"], [aria-modal="true"], [data-lightbox], .lightbox, .image-lightbox');
  } catch (_) {
    return false;
  }
}

function clampImageZoom(val) {
  return Math.max(MIN_IMAGE_ZOOM, Math.min(MAX_IMAGE_ZOOM, val));
}

function touchDistance(t1, t2) {
  var dx = (t2.clientX || 0) - (t1.clientX || 0);
  var dy = (t2.clientY || 0) - (t1.clientY || 0);
  return Math.sqrt(dx * dx + dy * dy);
}

function applyImageZoomTransform(img, scale, tx, ty) {
  if (!img || !img.style) return;
  if (scale <= 1.01) {
    img.style.transform = '';
    img.style.touchAction = '';
    imageZoomState.scale = 1;
    imageZoomState.tx = 0;
    imageZoomState.ty = 0;
    return;
  }
  img.style.touchAction = 'none';
  img.style.transformOrigin = 'center center';
  img.style.willChange = 'transform';
  img.style.transform = 'translate3d(' + tx.toFixed(1) + 'px,' + ty.toFixed(1) + 'px,0) scale(' + scale.toFixed(3) + ')';
}

function resetImageZoom() {
  if (imageZoomState.img) {
    applyImageZoomTransform(imageZoomState.img, 1, 0, 0);
  }
  imageZoomState.img = null;
  imageZoomState.scale = 1;
  imageZoomState.tx = 0;
  imageZoomState.ty = 0;
  imageZoomState.mode = 'none';
}

function onImageTouchStart(ev) {
  var target = ev && ev.target;
  if (!isLightboxImage(target)) return;
  var touches = ev.touches || [];
  if (imageZoomState.img && imageZoomState.img !== target) {
    resetImageZoom();
  }
  imageZoomState.img = target;

  if (touches.length === 2) {
    imageZoomState.mode = 'pinch';
    imageZoomState.pinchStartDist = Math.max(1, touchDistance(touches[0], touches[1]));
    imageZoomState.pinchStartScale = imageZoomState.scale || 1;
    if (ev.cancelable) ev.preventDefault();
    return;
  }

  if (touches.length === 1) {
    var now = Date.now();
    if (imageZoomState.lastTapImg === target && (now - imageZoomState.lastTapTime) < DOUBLE_TAP_MS) {
      imageZoomState.lastTapTime = 0;
      if (imageZoomState.scale > 1.05) {
        applyImageZoomTransform(target, 1, 0, 0);
      } else {
        imageZoomState.scale = DOUBLE_TAP_ZOOM;
        imageZoomState.tx = 0;
        imageZoomState.ty = 0;
        applyImageZoomTransform(target, DOUBLE_TAP_ZOOM, 0, 0);
      }
      if (ev.cancelable) ev.preventDefault();
      imageZoomState.mode = 'none';
      return;
    }
    imageZoomState.lastTapTime = now;
    imageZoomState.lastTapImg = target;

    if (imageZoomState.scale > 1.05) {
      imageZoomState.mode = 'pan';
      imageZoomState.panStartX = touches[0].clientX || 0;
      imageZoomState.panStartY = touches[0].clientY || 0;
      imageZoomState.panStartTx = imageZoomState.tx || 0;
      imageZoomState.panStartTy = imageZoomState.ty || 0;
    } else {
      imageZoomState.mode = 'none';
    }
  }
}

function onImageTouchMove(ev) {
  if (!imageZoomState.img || imageZoomState.mode === 'none') return;
  var touches = ev.touches || [];
  if (imageZoomState.mode === 'pinch' && touches.length === 2) {
    var dist = Math.max(1, touchDistance(touches[0], touches[1]));
    var nextScale = clampImageZoom(imageZoomState.pinchStartScale * (dist / imageZoomState.pinchStartDist));
    imageZoomState.scale = nextScale;
    applyImageZoomTransform(imageZoomState.img, nextScale, imageZoomState.tx, imageZoomState.ty);
    if (ev.cancelable) ev.preventDefault();
    return;
  }
  if (imageZoomState.mode === 'pan' && touches.length === 1 && imageZoomState.scale > 1.05) {
    var dx = (touches[0].clientX || 0) - imageZoomState.panStartX;
    var dy = (touches[0].clientY || 0) - imageZoomState.panStartY;
    imageZoomState.tx = imageZoomState.panStartTx + dx;
    imageZoomState.ty = imageZoomState.panStartTy + dy;
    applyImageZoomTransform(imageZoomState.img, imageZoomState.scale, imageZoomState.tx, imageZoomState.ty);
    if (ev.cancelable) ev.preventDefault();
  }
}

function onImageTouchEnd(ev) {
  var touches = ev && ev.touches ? ev.touches : [];
  if (touches.length === 0) {
    imageZoomState.mode = 'none';
    if (imageZoomState.img && imageZoomState.scale <= 1.05) {
      applyImageZoomTransform(imageZoomState.img, 1, 0, 0);
    }
  } else if (touches.length === 1 && imageZoomState.mode === 'pinch' && imageZoomState.scale > 1.05) {
    imageZoomState.mode = 'pan';
    imageZoomState.panStartX = touches[0].clientX || 0;
    imageZoomState.panStartY = touches[0].clientY || 0;
    imageZoomState.panStartTx = imageZoomState.tx || 0;
    imageZoomState.panStartTy = imageZoomState.ty || 0;
  }
}

function installImageLightboxZoom() {
  if (!doc || imageZoomInstalled) return;
  imageZoomInstalled = true;
  doc.addEventListener('touchstart', onImageTouchStart, { capture: true, passive: false });
  doc.addEventListener('touchmove', onImageTouchMove, { capture: true, passive: false });
  doc.addEventListener('touchend', onImageTouchEnd, { capture: true, passive: true });
  doc.addEventListener('touchcancel', onImageTouchEnd, { capture: true, passive: true });
}
