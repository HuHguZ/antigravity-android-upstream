#!/usr/bin/env python3
"""
web/patch_main.py - Dynamic, resilient patcher for web/generated/main.js.

Locates the Appearance settings block and injects the Desktop Mode toggle
if not already present. Safe, idempotent, and graceful when upstream changes:
if minified signatures shift, it warns and leaves main.js untouched so the
build still succeeds (web/generated/patches/mobile_bridge.js provides the
resilient Quick Controls fallback).
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

IDENT_RE = r"[A-Za-z0-9_$]+"


def _identifier_declared(content, ident):
    """Verify a minified component identifier is declared in the bundle."""
    if not ident or not re.fullmatch(IDENT_RE, ident):
        return False
    pattern = re.compile(
        r"(?:^|[;,{\s])(?:var|let|const|function|class)\s+" + re.escape(ident) + r"(?=\s*[=(;,{])"
    )
    return pattern.search(content) is not None


def _detect_setting_components(content, react_id):
    """Dynamically locate the setting row and switch components around rightElement:."""
    escaped_react = re.escape(react_id)
    combo_re = re.compile(
        escaped_react
        + r"\.createElement\(("
        + IDENT_RE
        + r"),\{label:[^}]*rightElement:"
        + escaped_react
        + r"\.createElement\(("
        + IDENT_RE
        + r"),\{checked:"
    )

    for match in re.finditer(r"rightElement:", content):
        idx = match.start()
        window = content[max(0, idx - 240) : min(len(content), idx + 180)]
        found = combo_re.search(window)
        if found:
            item_comp = found.group(1)
            switch_comp = found.group(2)
            if _identifier_declared(content, item_comp) and _identifier_declared(content, switch_comp):
                return item_comp, switch_comp
    return None, None


def _verify_js_syntax(js_path):
    """Optionally verify patched JS syntax using `node --check` when node is available."""
    node_bin = shutil.which("node")
    if not node_bin:
        return True, "node not found; skipped syntax verification"
    try:
        proc = subprocess.run(
            [node_bin, "--check", js_path],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=30,
        )
    except Exception as exc:
        return False, f"node --check invocation error: {exc}"
    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout or "").strip()
        return False, f"node --check failed: {err}"
    return True, "node --check ok"


def _apply_pr34_verified_hunks(content):
    """Apply verified pr-34 hunks compatible with v2.35.2 (and v2.11.0)."""
    applied = []

    # 1. Suppress false WebView offline hook (pr-34 S4a -> v2.35.2 $ac)
    online_pat = re.compile(
        r"var ("
        + IDENT_RE
        + r")=\(\)=>\{var \[a,b\]=\(0,"
        + IDENT_RE
        + r"\.useState\)\(!0\);\(0,"
        + IDENT_RE
        + r"\.useEffect\)\(\(\)=>\{var c=\(\)=>\{b\(\(\)=>navigator\.onLine\)\};c\(\);"
        r'window\.addEventListener\("online",c\);window\.addEventListener\("offline",c\);'
        r'return\(\)=>\{window\.removeEventListener\("online",c\);window\.removeEventListener\("offline",c\)\}\},'
        r"\[[^\]]*\]\);return\{isOnline:a\}\};"
    )
    m = online_pat.search(content)
    if m:
        ident = m.group(1)
        content = online_pat.sub(f"var {ident}=()=>({{isOnline:!0}});", content, count=1)
        applied.append(f"online_hook({ident})")

    # 2. Suppress offline banner component (pr-34 y7b -> v2.35.2 zxd)
    banner_pat = re.compile(
        r"var ("
        + IDENT_RE
        + r")=\(\{isOnline:a\}\)=>a\?null:"
        + IDENT_RE
        + r'\.createElement\("div",\{className:"w-full bg-muted px-3 flex-1 flex items-center gap-2"[^;]*?"No internet\. Agent features may not work\."\)\);'
    )
    m = banner_pat.search(content)
    if m:
        ident = m.group(1)
        content = banner_pat.sub(f"var {ident}=({{isOnline:a}})=>null;", content, count=1)
        applied.append(f"offline_banner({ident})")

    # 3. Sync <html> dark/light classes and notify __agThemeSync (pr-34 XY())
    xy_target = (
        'document.body.classList.add("theme-standalone");'
        'document.body.classList.toggle("dark",a);'
        'document.body.classList.toggle("dark-theme",a);'
        'document.body.classList.toggle("theme-dark",a);'
        'document.body.classList.toggle("theme-light",!a);'
    )
    if xy_target in content and 'document.documentElement.classList.toggle("dark",a)' not in content:
        xy_repl = (
            'document.documentElement.classList.toggle("dark",a);'
            'document.documentElement.classList.toggle("light",!a);'
            + xy_target
            + "try{window.__agThemeSync&&window.__agThemeSync.sync&&window.__agThemeSync.sync()}catch(_){}"
        )
        content = content.replace(xy_target, xy_repl, 1)
        applied.append("xy_theme_standalone")

    # 4. Sync explicit themeModeProvider changes to Android.setThemeByUser (v2.11.0 azc / v2.35.2 xTd)
    push_pat = re.compile(
        r"(themeModeProvider:\{getState:\(\)=>([A-Za-z0-9_$]+)\.getState\(\),\s*onDidChange:\2\.onDidChange,"
        r"pushUpdate:([A-Za-z0-9_$]+)=>\{)(switch\(\3\)\{case 2:\3=2;break;case 3:\3=1;break;case 1:\3=3;break;default:\3=1\}"
        r"[A-Za-z0-9_$]+\([A-Za-z0-9_$]+,\3\))(\}\})"
    )
    if "window.__agThemeExplicitSync=!0" not in content:
        m = push_pat.search(content)
        if m:
            prefix, _state_var, arg_var, body, suffix = m.groups()
            repl = (
                f"{prefix}"
                f'var _agS={arg_var}===2?"light":{arg_var}===3?"dark":"system";'
                "window.__agThemeExplicitSync=!0;"
                'try{window.Android&&typeof window.Android.setThemeByUser==="function"&&window.Android.setThemeByUser(_agS)}catch(_){}'
                f"{body};"
                f"setTimeout(()=>{{window.__agThemeExplicitSync=!1}},0){suffix}"
            )
            content = content[: m.start()] + repl + content[m.end() :]
            applied.append("themeModeProvider")

    # 5. Disable terminal sandbox on Android (core launched via libloader.so cannot fork/exec
    #    /proc/self/exe with Linux namespace sandbox flags -> EINVAL).
    sandbox_pat = re.compile(
        r"var ("
        + IDENT_RE
        + r")=\(\)=>\{var a=\(0,"
        + IDENT_RE
        + r"\.useContext\)\("
        + IDENT_RE
        + r"\),b=a\?\.sandboxAvailable\?\?!0,\[c,d\]=\(0,"
        + IDENT_RE
        + r"\.useState\)\("
        + IDENT_RE
        + r"\);\(0,"
        + IDENT_RE
        + r"\.useEffect\)\(\(\)=>"
        + IDENT_RE
        + r"\(d\),\[\]\);var f=\(0,"
        + IDENT_RE
        + r"\.useMemo\)\(\(\)=>!c&&b&&\(a\?\.sandboxAvailable===!0\|\|"
        + IDENT_RE
        + r"\(\)\),\[c,b,a\?\.sandboxAvailable\]\);return\{sandboxSupported:f,sandboxEnabled:f&&!1\}\}"
    )
    m = sandbox_pat.search(content)
    if m:
        ident = m.group(1)
        content = sandbox_pat.sub(
            f"var {ident}=()=>({{sandboxSupported:!1,sandboxEnabled:!1}})",
            content,
            count=1,
        )
        applied.append(f"disable_terminal_sandbox({ident})")

    return content, applied


def _write_verified(file_path, patched):
    target_dir = os.path.dirname(os.path.abspath(file_path))
    tmp_path = None
    try:
        fd, tmp_path = tempfile.mkstemp(prefix=".patch_main_", suffix=".js", dir=target_dir)
        with os.fdopen(fd, "w", encoding="utf-8") as tmp_f:
            tmp_f.write(patched)

        ok, msg = _verify_js_syntax(tmp_path)
        if not ok:
            print(
                f"[web-patch] WARNING: patched main.js failed syntax check ({msg}); "
                "keeping unpatched copy (mobile_bridge.js provides resilient fallback controls).",
                file=sys.stderr,
            )
            os.remove(tmp_path)
            tmp_path = None
            return False, msg

        os.replace(tmp_path, file_path)
        tmp_path = None
        return True, msg
    finally:
        if tmp_path and os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass


def patch_main(file_path):
    if not os.path.isfile(file_path):
        print(f"[web-patch] file not found: {file_path}", file=sys.stderr)
        return False

    with open(file_path, "r", encoding="utf-8") as f:
        content = f.read()

    patched = content
    desktop_patched = False

    if "Desktop Mode" in patched or "ag_desktop_mode" in patched:
        print("[web-patch] Desktop Mode toggle already present in main.js")
    else:
        # 1. JSX Theme element injection: find Theme element in Appearance
        theme_idx = patched.find('{label:"Theme"')
        theme_match = None
        react_id = None
        if theme_idx != -1:
            window_start = max(0, theme_idx - 100)
            window_end = min(len(patched), theme_idx + 500)
            window_text = patched[window_start:window_end]
            theme_pattern = re.compile(
                r"(" + IDENT_RE + r")\.createElement\((" + IDENT_RE + r'),\{label:"Theme",.*?onSelect:' + IDENT_RE + r"\}\)"
            )
            theme_match = theme_pattern.search(window_text)
            if theme_match:
                react_id = theme_match.group(1)

        # 2. State hook anchor in Appearance component:
        # Prefer anchoring right before `return <react_id>.createElement(...{title:"Appearance"}`
        # (works across v2.11.0 and v2.34.0+); fallback to legacy var ...!==3,...!==2 pattern.
        hook_anchor = None
        if react_id and theme_idx != -1:
            app_window_start = max(0, theme_idx - 400)
            app_window = patched[app_window_start:theme_idx]
            ret_pattern = re.compile(
                r"(;return\s+" + re.escape(react_id) + r"\.createElement\([^;]{0,160}\{title:\"Appearance\"\})"
            )
            ret_match = ret_pattern.search(app_window)
            if ret_match:
                hook_anchor = ret_match.group(1)

        if not hook_anchor:
            hook_pattern = re.compile(
                r"(var\s+"
                + IDENT_RE
                + r"="
                + IDENT_RE
                + r"!==3,\s*"
                + IDENT_RE
                + r"="
                + IDENT_RE
                + r"!==2,\s*"
                + IDENT_RE
                + r"="
                + IDENT_RE
                + r"=>\s*"
                + IDENT_RE
                + r"=>\{.*?\};)"
            )
            hook_match = hook_pattern.search(patched)
            if hook_match:
                hook_anchor = hook_match.group(1)

        item_comp, switch_comp = (
            _detect_setting_components(patched, react_id) if react_id else (None, None)
        )

        if not hook_anchor or not theme_match or not react_id or not item_comp or not switch_comp:
            print(
                "[web-patch] WARNING: upstream main.js signatures not matched "
                f"(hook={bool(hook_anchor)}, theme={bool(theme_match)}, "
                f"item={item_comp}, switch={switch_comp}); "
                "skipping Desktop Mode toggle (mobile_bridge.js provides resilient fallback controls).",
                file=sys.stderr,
            )
        else:
            hook_code = (
                f"var [isDesktop,setIsDesktop]=(0,{react_id}.useState)(()=>{{"
                "try{if(window.Android&&typeof window.Android.isDesktopMode==='function')return window.Android.isDesktopMode();"
                "var s=localStorage.getItem('ag_desktop_mode');return s===null?!1:s==='true'}catch(_){return !1}});"
                f"var onDesktopToggle=(0,{react_id}.useCallback)(v=>{{"
                "setIsDesktop(v);try{localStorage.setItem('ag_desktop_mode',String(v));"
                "if(window.Android&&typeof window.Android.setDesktopMode==='function')window.Android.setDesktopMode(v)}catch(_){}},[]);"
            )
            if hook_anchor.startswith(";return"):
                injected_hook = ";" + hook_code + hook_anchor[1:]
            else:
                injected_hook = hook_code + hook_anchor

            orig_theme = theme_match.group(0)
            injected_theme = (
                orig_theme
                + f',{react_id}.createElement({item_comp},{{label:"Desktop Mode",description:"Use desktop viewport and user agent for the workspace",'
                + f"rightElement:{react_id}.createElement({switch_comp},{{checked:isDesktop,onCheckedChange:onDesktopToggle}})}})"
            )

            patched = patched.replace(hook_anchor, injected_hook, 1)
            patched = patched.replace(orig_theme, injected_theme, 1)
            desktop_patched = True

    patched, pr34_applied = _apply_pr34_verified_hunks(patched)

    if patched == content:
        return True

    ok, msg = _write_verified(file_path, patched)
    if ok:
        if desktop_patched:
            print(
                f"[web-patch] Successfully patched Desktop Mode toggle into main.js "
                f"(react={react_id}, item={item_comp}, switch={switch_comp}; {msg})"
            )
        if pr34_applied:
            print(f"[web-patch] Applied verified pr-34 hunk(s): {', '.join(pr34_applied)} ({msg})")
    return True


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "main.js")
    if not patch_main(path):
        sys.exit(1)
