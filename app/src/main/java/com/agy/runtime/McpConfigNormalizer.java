package com.agy.runtime;

import android.util.Log;

import com.agy.util.AtomicFileWriter;
import com.agy.util.IoUtil;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.util.Iterator;

/**
 * Normalizes and migrates stdio entries in {@code mcp_config.json} for Android:
 * <ul>
 *   <li>Migrates Docker-based {@code github-mcp-server} entries to the native
 *       {@code $PREFIX/bin/github-mcp-server} binary with {@code ["stdio"]},
 *       preserving user {@code env} variables such as
 *       {@code GITHUB_PERSONAL_ACCESS_TOKEN}.</li>
 *   <li>Ensures every stdio MCP server injects {@code $PREFIX/bin} into
 *       {@code PATH} and {@code $PREFIX/lib} into {@code LD_LIBRARY_PATH}, so
 *       Termux/Bionic binaries run without missing-executable or
 *       {@code CANNOT LINK EXECUTABLE} errors even though the glibc core strips
 *       {@code LD_LIBRARY_PATH} from its own process environment.</li>
 * </ul>
 */
public final class McpConfigNormalizer {

    private static final String TAG = "McpConfigNormalizer";

    public static final String MCP_CONFIG_NAME = "mcp_config.json";
    public static final String GITHUB_MCP_SERVER_KEY = "github-mcp-server";
    public static final String GITHUB_MCP_BINARY_NAME = "github-mcp-server";
    public static final String GITHUB_MCP_DOCKER_IMAGE = "ghcr.io/github/github-mcp-server";

    public static final class Result {
        public final boolean changed;
        public final boolean needsGithubMcpBinary;
        public final int migratedCount;

        public Result(boolean changed, boolean needsGithubMcpBinary, int migratedCount) {
            this.changed = changed;
            this.needsGithubMcpBinary = needsGithubMcpBinary;
            this.migratedCount = migratedCount;
        }
    }

    private McpConfigNormalizer() {
    }

    public static Result normalizeFile(File target,
                                       String homePath,
                                       String prefixPath,
                                       String runtimeBinPath) {
        if (target == null || !target.isFile() || target.length() == 0L) {
            return new Result(false, false, 0);
        }
        try {
            String existingText;
            try (FileInputStream in = new FileInputStream(target)) {
                existingText = IoUtil.readAll(in, "UTF-8").trim();
            }
            if (existingText.isEmpty()) {
                return new Result(false, false, 0);
            }
            JSONObject root;
            try {
                root = new JSONObject(existingText);
            } catch (Exception parseErr) {
                Log.w(TAG, "leaving invalid mcp_config.json untouched: " + target);
                return new Result(false, false, 0);
            }

            Result result = normalizeObject(root, homePath, prefixPath, runtimeBinPath);
            if (result.changed) {
                AtomicFileWriter.writeText(target, root.toString(2) + "\n");
                Log.i(TAG, "normalized mcp_config.json at " + target
                        + " (migrated=" + result.migratedCount + ")");
            }
            return result;
        } catch (Exception e) {
            Log.w(TAG, "failed normalizing mcp_config at " + target + ": " + e.getMessage());
            return new Result(false, false, 0);
        }
    }

    public static Result normalizeObject(JSONObject root,
                                         String homePath,
                                         String prefixPath,
                                         String runtimeBinPath) {
        if (root == null || prefixPath == null || prefixPath.isEmpty()) {
            return new Result(false, false, 0);
        }
        JSONObject mcpServers = root.optJSONObject("mcpServers");
        if (mcpServers == null) {
            return new Result(false, false, 0);
        }

        String prefixBin = prefixPath + "/bin";
        String prefixLib = prefixPath + "/lib";
        String githubMcpBin = prefixBin + "/" + GITHUB_MCP_BINARY_NAME;

        boolean changed = false;
        boolean needsGithubMcpBinary = false;
        int migratedCount = 0;

        Iterator<String> keys = mcpServers.keys();
        while (keys.hasNext()) {
            String serverKey = keys.next();
            JSONObject spec = mcpServers.optJSONObject(serverKey);
            if (spec == null) {
                continue;
            }

            String cmd = spec.optString("command", "").trim();
            String serverUrl = spec.optString("serverUrl", "").trim();
            String url = spec.optString("url", "").trim();
            if (cmd.isEmpty() && (!serverUrl.isEmpty() || !url.isEmpty())) {
                // Remote HTTP/SSE MCP server; no local process env needed.
                continue;
            }

            JSONArray args = spec.optJSONArray("args");
            boolean isGithubMcp = isGithubMcpServer(serverKey, args);
            boolean isDocker = isDockerCommand(cmd);

            if (isDocker && isGithubMcp) {
                try {
                    spec.put("command", githubMcpBin);
                    JSONArray newArgs = new JSONArray();
                    newArgs.put("stdio");
                    spec.put("args", newArgs);
                    changed = true;
                    needsGithubMcpBinary = true;
                    migratedCount++;
                    Log.i(TAG, "migrated docker github-mcp-server entry '" + serverKey
                            + "' to " + githubMcpBin + " stdio");
                } catch (Exception e) {
                    Log.w(TAG, "failed migrating github-mcp-server entry '" + serverKey
                            + "': " + e.getMessage());
                }
            } else if (isDocker) {
                Log.w(TAG, "MCP server '" + serverKey
                        + "' uses 'docker', which is not available on Android");
            } else if (isGithubMcp && (githubMcpBin.equals(cmd) || GITHUB_MCP_BINARY_NAME.equals(cmd))) {
                needsGithubMcpBinary = true;
            }

            if (cmd.isEmpty() && !isGithubMcp) {
                continue;
            }

            if (ensureAndroidEnv(spec, homePath, prefixPath, prefixBin, prefixLib, runtimeBinPath)) {
                changed = true;
            }
        }

        return new Result(changed, needsGithubMcpBinary, migratedCount);
    }

    private static boolean ensureAndroidEnv(JSONObject spec,
                                            String homePath,
                                            String prefixPath,
                                            String prefixBin,
                                            String prefixLib,
                                            String runtimeBinPath) {
        boolean updated = false;
        try {
            JSONObject envObj = spec.optJSONObject("env");
            if (envObj == null) {
                envObj = new JSONObject();
                spec.put("env", envObj);
                updated = true;
            }

            // Ensure $PREFIX/lib is present in LD_LIBRARY_PATH without overwriting extra entries.
            String currentLd = envObj.optString("LD_LIBRARY_PATH", "").trim();
            if (currentLd.isEmpty()) {
                envObj.put("LD_LIBRARY_PATH", prefixLib);
                updated = true;
            } else if (!hasPathEntry(currentLd, prefixLib)) {
                envObj.put("LD_LIBRARY_PATH", prefixLib + ":" + currentLd);
                updated = true;
            }

            // Ensure $PREFIX/bin (and /system/bin) is present in PATH.
            String currentPath = envObj.optString("PATH", "").trim();
            if (currentPath.isEmpty()) {
                envObj.put("PATH", prefixBin + ":/system/bin");
                updated = true;
            } else {
                String nextPath = currentPath;
                if (!hasPathEntry(nextPath, prefixBin)) {
                    nextPath = prefixBin + ":" + nextPath;
                }
                if (!hasPathEntry(nextPath, "/system/bin")) {
                    nextPath = nextPath + ":/system/bin";
                }
                if (!nextPath.equals(currentPath)) {
                    envObj.put("PATH", nextPath);
                    updated = true;
                }
            }

            // Preserve any existing HOME/PREFIX overrides; only populate when absent.
            if (homePath != null && !homePath.isEmpty() && envObj.optString("HOME", "").trim().isEmpty()) {
                envObj.put("HOME", homePath);
                updated = true;
            }
            if (envObj.optString("PREFIX", "").trim().isEmpty()) {
                envObj.put("PREFIX", prefixPath);
                updated = true;
            }
        } catch (Exception e) {
            Log.w(TAG, "failed updating MCP env: " + e.getMessage());
        }
        return updated;
    }

    static boolean isDockerCommand(String cmd) {
        if (cmd == null) {
            return false;
        }
        String trimmed = cmd.trim();
        return "docker".equals(trimmed) || trimmed.endsWith("/docker");
    }

    static boolean isGithubMcpServer(String serverKey, JSONArray args) {
        if (GITHUB_MCP_SERVER_KEY.equals(serverKey)) {
            return true;
        }
        if (args == null) {
            return false;
        }
        for (int i = 0; i < args.length(); i++) {
            String arg = args.optString(i, "");
            if (arg.contains(GITHUB_MCP_DOCKER_IMAGE) || arg.contains(GITHUB_MCP_BINARY_NAME)) {
                return true;
            }
        }
        return false;
    }

    static boolean hasPathEntry(String colonSeparated, String target) {
        if (colonSeparated == null || colonSeparated.isEmpty() || target == null || target.isEmpty()) {
            return false;
        }
        String[] parts = colonSeparated.split(":");
        for (String part : parts) {
            if (target.equals(part.trim())) {
                return true;
            }
        }
        return false;
    }
}
