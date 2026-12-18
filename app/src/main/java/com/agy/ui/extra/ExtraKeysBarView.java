package com.agy.ui.extra;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.ViewGroup;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Termux-style two-row Android-SDK extra-keys bar for terminal and chat shortcuts.
 * Docked above the IME keyboard when visible; every child is non-focusable so
 * tapping keys never steals focus from the WebView or dismisses the keyboard.
 */
public final class ExtraKeysBarView extends LinearLayout {

    private static final String PREFS = "agy_prefs";
    private static final String KEY_EXTRA_KEYS_VISIBLE = "extra_keys_visible";

    public interface Listener {
        void onKeyPressed(String key, boolean ctrlActive, boolean altActive);
        void onHideRequested();
    }

    private final View topDivider;
    private final LinearLayout contextualRowContainer;
    private final LinearLayout ctrlShortcutsContainer;
    private final LinearLayout altShortcutsContainer;
    private final LinearLayout symbolsContainer;
    private final LinearLayout row1;
    private final LinearLayout row2;
    private final TextView ctrlButton;
    private final TextView altButton;
    private final TextView symButton;
    private final TextView hideButton;

    private final List<TextView> normalKeyButtons = new ArrayList<>();
    private final List<TextView> ctrlShortcutButtons = new ArrayList<>();
    private final List<TextView> altShortcutButtons = new ArrayList<>();
    private final List<TextView> symbolButtons = new ArrayList<>();

    private Listener listener;
    private boolean darkTheme = true;
    private boolean ctrlActive = false;
    private boolean altActive = false;
    private boolean symbolsVisible = false;

    public ExtraKeysBarView(Context context) {
        super(context);
        setOrientation(VERTICAL);
        setFocusable(false);
        setFocusableInTouchMode(false);

        int padH = dp(4);
        int padV = dp(3);

        topDivider = new View(context);
        topDivider.setFocusable(false);
        topDivider.setFocusableInTouchMode(false);
        addView(topDivider, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        // Contextual strip revealed when sticky CTRL, ALT, or SYM is toggled on.
        contextualRowContainer = new LinearLayout(context);
        contextualRowContainer.setOrientation(HORIZONTAL);
        contextualRowContainer.setPadding(padH, padV, padH, 0);
        contextualRowContainer.setFocusable(false);
        contextualRowContainer.setFocusableInTouchMode(false);
        contextualRowContainer.setVisibility(GONE);
        addView(contextualRowContainer, new LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        HorizontalScrollView ctxScroll = new HorizontalScrollView(context);
        ctxScroll.setHorizontalScrollBarEnabled(false);
        ctxScroll.setFillViewport(false);
        ctxScroll.setFocusable(false);
        ctxScroll.setFocusableInTouchMode(false);
        contextualRowContainer.addView(ctxScroll,
                new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout ctxInner = new LinearLayout(context);
        ctxInner.setOrientation(HORIZONTAL);
        ctxInner.setGravity(Gravity.CENTER_VERTICAL);
        ctxInner.setFocusable(false);
        ctxInner.setFocusableInTouchMode(false);
        ctxScroll.addView(ctxInner, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        ctrlShortcutsContainer = new LinearLayout(context);
        ctrlShortcutsContainer.setOrientation(HORIZONTAL);
        ctrlShortcutsContainer.setGravity(Gravity.CENTER_VERTICAL);
        ctrlShortcutsContainer.setFocusable(false);
        ctrlShortcutsContainer.setFocusableInTouchMode(false);
        ctrlShortcutsContainer.setVisibility(GONE);
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^C", "c");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^D", "d");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^Z", "z");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^L", "l");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^A", "a");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^E", "e");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^R", "r");
        addCtrlShortcut(ctxInner, ctrlShortcutsContainer, "^W", "w");
        ctxInner.addView(ctrlShortcutsContainer, new LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        altShortcutsContainer = new LinearLayout(context);
        altShortcutsContainer.setOrientation(HORIZONTAL);
        altShortcutsContainer.setGravity(Gravity.CENTER_VERTICAL);
        altShortcutsContainer.setFocusable(false);
        altShortcutsContainer.setFocusableInTouchMode(false);
        altShortcutsContainer.setVisibility(GONE);
        addAltShortcut(ctxInner, altShortcutsContainer, "M-B", "b");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-F", "f");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-D", "d");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-U", "u");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-L", "l");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-.", ".");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-\u2190", "ArrowLeft");
        addAltShortcut(ctxInner, altShortcutsContainer, "M-\u2192", "ArrowRight");
        ctxInner.addView(altShortcutsContainer, new LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        symbolsContainer = new LinearLayout(context);
        symbolsContainer.setOrientation(HORIZONTAL);
        symbolsContainer.setGravity(Gravity.CENTER_VERTICAL);
        symbolsContainer.setFocusable(false);
        symbolsContainer.setFocusableInTouchMode(false);
        symbolsContainer.setVisibility(GONE);
        addSymbolKey(symbolsContainer, "/", "/");
        addSymbolKey(symbolsContainer, "-", "-");
        addSymbolKey(symbolsContainer, "|", "|");
        addSymbolKey(symbolsContainer, "~", "~");
        addSymbolKey(symbolsContainer, "@", "@");
        addSymbolKey(symbolsContainer, "\\", "\\");
        addSymbolKey(symbolsContainer, "[", "[");
        addSymbolKey(symbolsContainer, "]", "]");
        ctxInner.addView(symbolsContainer, new LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Row 1 (Termux-style): ESC | SYM | HOME | ↑ | END | PGUP | ✕
        row1 = new LinearLayout(context);
        row1.setOrientation(HORIZONTAL);
        row1.setGravity(Gravity.CENTER_VERTICAL);
        row1.setPadding(padH, padV, padH, dp(2));
        row1.setFocusable(false);
        row1.setFocusableInTouchMode(false);
        addView(row1, new LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        addGridKeyButton(row1, "ESC", "ESC", "Escape");
        symButton = createGridKeyCap(context, "\u2261", "Symbols");
        symButton.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                symbolsVisible = !symbolsVisible;
                updateContextualVisibility();
                updateModifierStyles();
            }
        });
        row1.addView(symButton, gridKeyLayoutParams());
        addGridKeyButton(row1, "HOME", "Home", "Home");
        addGridKeyButton(row1, "\u2191", "ArrowUp", "Up Arrow");
        addGridKeyButton(row1, "END", "End", "End");
        addGridKeyButton(row1, "PGUP", "PageUp", "Page Up");

        hideButton = createGridKeyCap(context, "\u2715", "Hide extra keys");
        hideButton.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                resetStickyModifiers();
                symbolsVisible = false;
                updateContextualVisibility();
                updateModifierStyles();
                if (listener != null) {
                    listener.onHideRequested();
                }
            }
        });
        row1.addView(hideButton, gridKeyLayoutParamsLast());

        // Row 2 (Termux-style): TAB | CTRL | ALT | ← | ↓ | → | PGDN
        row2 = new LinearLayout(context);
        row2.setOrientation(HORIZONTAL);
        row2.setGravity(Gravity.CENTER_VERTICAL);
        row2.setPadding(padH, dp(1), padH, padV);
        row2.setFocusable(false);
        row2.setFocusableInTouchMode(false);
        addView(row2, new LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        addGridKeyButton(row2, "TAB", "TAB", "Tab");

        ctrlButton = createGridKeyCap(context, "CTRL", "Control modifier");
        ctrlButton.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                setCtrlActive(!ctrlActive);
            }
        });
        row2.addView(ctrlButton, gridKeyLayoutParams());

        altButton = createGridKeyCap(context, "ALT", "Alt modifier");
        altButton.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                setAltActive(!altActive);
            }
        });
        row2.addView(altButton, gridKeyLayoutParams());

        addGridKeyButton(row2, "\u2190", "ArrowLeft", "Left Arrow");
        addGridKeyButton(row2, "\u2193", "ArrowDown", "Down Arrow");
        addGridKeyButton(row2, "\u2192", "ArrowRight", "Right Arrow");
        addGridKeyButtonLast(row2, "PGDN", "PageDown", "Page Down");

        applyTheme(true);
    }

    public void setListener(Listener listener) {
        this.listener = listener;
    }

    public void applyTheme(boolean dark) {
        this.darkTheme = dark;
        int barBg = dark ? 0xFF141418 : 0xFFF3F4F6;
        int dividerColor = dark ? 0xFF2B2B32 : 0xFFD4D4D8;
        int keyBg = dark ? 0xFF222229 : 0xFFFFFFFF;
        int keyPressed = dark ? 0xFF3A3A46 : 0xFFE4E4E7;
        int keyBorder = dark ? 0xFF34343E : 0xFFD4D4D8;
        int keyText = dark ? 0xFFF2F2F5 : 0xFF18181B;
        int hideBg = dark ? 0xFF1C1C22 : 0xFFE4E4E7;
        int hideText = dark ? 0xFFA1A1AA : 0xFF52525B;

        setBackgroundColor(barBg);
        topDivider.setBackgroundColor(dividerColor);

        for (TextView btn : normalKeyButtons) {
            btn.setBackground(makeKeyBackground(keyBg, keyPressed, keyBorder));
            btn.setTextColor(keyText);
        }
        int ctrlBg = dark ? 0xFF1E3A5F : 0xFFDBEAFE;
        int ctrlPressed = dark ? 0xFF2563EB : 0xFFBFDBFE;
        int ctrlBorder = dark ? 0xFF3B82F6 : 0xFF93C5FD;
        int ctrlText = dark ? 0xFFEFF6FF : 0xFF1D4ED8;
        for (TextView btn : ctrlShortcutButtons) {
            btn.setBackground(makeKeyBackground(ctrlBg, ctrlPressed, ctrlBorder));
            btn.setTextColor(ctrlText);
        }
        int altBg = dark ? 0xFF3B2459 : 0xFFEDE9FE;
        int altPressed = dark ? 0xFF7C3AED : 0xFFDDD6FE;
        int altBorder = dark ? 0xFF8B5CF6 : 0xFFC4B5FD;
        int altText = dark ? 0xFFF5F3FF : 0xFF5B21B6;
        for (TextView btn : altShortcutButtons) {
            btn.setBackground(makeKeyBackground(altBg, altPressed, altBorder));
            btn.setTextColor(altText);
        }
        for (TextView btn : symbolButtons) {
            btn.setBackground(makeKeyBackground(keyBg, keyPressed, keyBorder));
            btn.setTextColor(keyText);
        }
        hideButton.setBackground(makeKeyBackground(hideBg, keyPressed, keyBorder));
        hideButton.setTextColor(hideText);

        updateModifierStyles();
    }

    public void resetStickyModifiers() {
        ctrlActive = false;
        altActive = false;
        updateContextualVisibility();
        updateModifierStyles();
    }

    private void setCtrlActive(boolean active) {
        this.ctrlActive = active;
        updateContextualVisibility();
        updateModifierStyles();
    }

    private void setAltActive(boolean active) {
        this.altActive = active;
        updateContextualVisibility();
        updateModifierStyles();
    }

    private void updateContextualVisibility() {
        ctrlShortcutsContainer.setVisibility(ctrlActive ? VISIBLE : GONE);
        altShortcutsContainer.setVisibility(altActive ? VISIBLE : GONE);
        symbolsContainer.setVisibility(symbolsVisible ? VISIBLE : GONE);
        boolean anyVisible = ctrlActive || altActive || symbolsVisible;
        contextualRowContainer.setVisibility(anyVisible ? VISIBLE : GONE);
    }

    private void updateModifierStyles() {
        int keyBg = darkTheme ? 0xFF222229 : 0xFFFFFFFF;
        int keyPressed = darkTheme ? 0xFF3A3A46 : 0xFFE4E4E7;
        int keyBorder = darkTheme ? 0xFF34343E : 0xFFD4D4D8;
        int keyText = darkTheme ? 0xFFF2F2F5 : 0xFF18181B;

        if (ctrlActive) {
            ctrlButton.setBackground(makeKeyBackground(0xFF2563EB, 0xFF1D4ED8, 0xFF60A5FA));
            ctrlButton.setTextColor(Color.WHITE);
        } else {
            ctrlButton.setBackground(makeKeyBackground(keyBg, keyPressed, keyBorder));
            ctrlButton.setTextColor(keyText);
        }

        if (altActive) {
            altButton.setBackground(makeKeyBackground(0xFF7C3AED, 0xFF6D28D9, 0xFFA78BFA));
            altButton.setTextColor(Color.WHITE);
        } else {
            altButton.setBackground(makeKeyBackground(keyBg, keyPressed, keyBorder));
            altButton.setTextColor(keyText);
        }

        if (symbolsVisible) {
            symButton.setBackground(makeKeyBackground(0xFF0F766E, 0xFF115E59, 0xFF2DD4BF));
            symButton.setTextColor(Color.WHITE);
        } else {
            symButton.setBackground(makeKeyBackground(keyBg, keyPressed, keyBorder));
            symButton.setTextColor(keyText);
        }
    }

    private void addGridKeyButton(LinearLayout row, String label, final String keyValue, String desc) {
        addGridKeyButtonInternal(row, label, keyValue, desc, gridKeyLayoutParams());
    }

    private void addGridKeyButtonLast(LinearLayout row, String label, final String keyValue, String desc) {
        addGridKeyButtonInternal(row, label, keyValue, desc, gridKeyLayoutParamsLast());
    }

    private void addGridKeyButtonInternal(LinearLayout row, String label, final String keyValue,
                                          String desc, LayoutParams lp) {
        TextView btn = createGridKeyCap(getContext(), label, desc);
        btn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                boolean withCtrl = ctrlActive;
                boolean withAlt = altActive;
                if (withCtrl || withAlt) {
                    resetStickyModifiers();
                }
                if (listener != null) {
                    listener.onKeyPressed(keyValue, withCtrl, withAlt);
                }
            }
        });
        normalKeyButtons.add(btn);
        row.addView(btn, lp);
    }

    private void addCtrlShortcut(LinearLayout ignoredParent, LinearLayout container,
                                 String label, final String keyValue) {
        TextView btn = createStripKeyCap(getContext(), label, "Ctrl+" + keyValue);
        btn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                boolean withAlt = altActive;
                resetStickyModifiers();
                if (listener != null) {
                    listener.onKeyPressed(keyValue, true, withAlt);
                }
            }
        });
        ctrlShortcutButtons.add(btn);
        container.addView(btn, stripKeyLayoutParams());
    }

    private void addAltShortcut(LinearLayout ignoredParent, LinearLayout container,
                                String label, final String keyValue) {
        TextView btn = createStripKeyCap(getContext(), label, "Alt+" + keyValue);
        btn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                boolean withCtrl = ctrlActive;
                resetStickyModifiers();
                if (listener != null) {
                    listener.onKeyPressed(keyValue, withCtrl, true);
                }
            }
        });
        altShortcutButtons.add(btn);
        container.addView(btn, stripKeyLayoutParams());
    }

    private void addSymbolKey(LinearLayout container, String label, final String keyValue) {
        TextView btn = createStripKeyCap(getContext(), label, label);
        btn.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                hapticTap(v);
                boolean withCtrl = ctrlActive;
                boolean withAlt = altActive;
                if (withCtrl || withAlt) {
                    resetStickyModifiers();
                }
                if (listener != null) {
                    listener.onKeyPressed(keyValue, withCtrl, withAlt);
                }
            }
        });
        symbolButtons.add(btn);
        container.addView(btn, stripKeyLayoutParams());
    }

    private TextView createGridKeyCap(Context context, String label, String desc) {
        TextView tv = new TextView(context);
        tv.setText(label);
        tv.setContentDescription(desc);
        tv.setGravity(Gravity.CENTER);
        tv.setSingleLine(true);
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        tv.setMinHeight(dp(34));
        tv.setPadding(dp(2), 0, dp(2), 0);
        tv.setClickable(true);
        tv.setFocusable(false);
        tv.setFocusableInTouchMode(false);
        return tv;
    }

    private TextView createStripKeyCap(Context context, String label, String desc) {
        TextView tv = new TextView(context);
        tv.setText(label);
        tv.setContentDescription(desc);
        tv.setGravity(Gravity.CENTER);
        tv.setSingleLine(true);
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        tv.setMinWidth(dp(38));
        tv.setPadding(dp(9), 0, dp(9), 0);
        tv.setClickable(true);
        tv.setFocusable(false);
        tv.setFocusableInTouchMode(false);
        return tv;
    }

    private LayoutParams gridKeyLayoutParams() {
        LayoutParams lp = new LayoutParams(0, dp(34), 1.0f);
        lp.rightMargin = dp(3);
        return lp;
    }

    private LayoutParams gridKeyLayoutParamsLast() {
        return new LayoutParams(0, dp(34), 1.0f);
    }

    private LayoutParams stripKeyLayoutParams() {
        LayoutParams lp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(30));
        lp.rightMargin = dp(4);
        return lp;
    }

    private StateListDrawable makeKeyBackground(int normalColor, int pressedColor, int strokeColor) {
        float radius = dp(6);
        int stroke = dp(1);

        GradientDrawable normal = new GradientDrawable();
        normal.setShape(GradientDrawable.RECTANGLE);
        normal.setCornerRadius(radius);
        normal.setColor(normalColor);
        normal.setStroke(stroke, strokeColor);

        GradientDrawable pressed = new GradientDrawable();
        pressed.setShape(GradientDrawable.RECTANGLE);
        pressed.setCornerRadius(radius);
        pressed.setColor(pressedColor);
        pressed.setStroke(stroke, strokeColor);

        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, pressed);
        states.addState(new int[]{}, normal);
        return states;
    }

    private void hapticTap(View v) {
        try {
            if (!v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)) {
                v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            }
        } catch (Throwable ignored) {
        }
    }

    private int dp(int value) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics()));
    }

    public static boolean isVisiblePref(Context context) {
        if (context == null) {
            return false;
        }
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
                .getBoolean(KEY_EXTRA_KEYS_VISIBLE, false);
    }

    public static void setVisiblePref(Context context, boolean visible) {
        if (context == null) {
            return;
        }
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
                .edit()
                .putBoolean(KEY_EXTRA_KEYS_VISIBLE, visible)
                .apply();
    }
}
