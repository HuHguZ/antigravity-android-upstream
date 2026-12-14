package com.agy.runtime;

import android.content.Context;
import android.os.FileObserver;
import android.util.Log;

import com.agy.install.EnvPaths;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Watches {@code mcp_config.json} directories while the core server is running
 * so any newly added Docker-based {@code github-mcp-server} config written by
 * the upstream MCP Store (or any stdio server missing {@code PATH}/
 * {@code LD_LIBRARY_PATH}) is immediately migrated and normalized for Android.
 */
public final class McpConfigWatcher {

    private static final String TAG = "McpConfigWatcher";
    private static final int EVENT_MASK =
            FileObserver.CLOSE_WRITE | FileObserver.MOVED_TO | FileObserver.CREATE;

    private final Context appContext;
    private final List<File> targetDirs = new ArrayList<>();
    private final List<FileObserver> observers = new ArrayList<>();
    private final AtomicBoolean running = new AtomicBoolean(false);
    private final AtomicBoolean writing = new AtomicBoolean(false);
    private ExecutorService executor;

    public McpConfigWatcher(Context context, RuntimeManager runtime) {
        this.appContext = context.getApplicationContext();
        File configDir = runtime.getProjectsDir() != null
                ? runtime.getProjectsDir().getParentFile()
                : null;
        addUniqueDir(configDir);
        addUniqueDir(runtime.getAppDataDir());
        File geminiDir = runtime.getGeminiDir();
        if (geminiDir != null) {
            addUniqueDir(new File(geminiDir, "antigravity"));
        }
    }

    public synchronized void start() {
        if (!running.compareAndSet(false, true)) {
            return;
        }
        executor = Executors.newSingleThreadExecutor(r -> {
            Thread t = new Thread(r, "McpConfigWatcher");
            t.setDaemon(true);
            return t;
        });

        for (final File dir : targetDirs) {
            if (!dir.isDirectory() && !dir.mkdirs()) {
                continue;
            }
            final File configFile = new File(dir, McpConfigNormalizer.MCP_CONFIG_NAME);
            FileObserver observer = new FileObserver(dir.getAbsolutePath(), EVENT_MASK) {
                @Override
                public void onEvent(int event, String path) {
                    if (path == null || !McpConfigNormalizer.MCP_CONFIG_NAME.equals(path)) {
                        return;
                    }
                    if (writing.get()) {
                        return;
                    }
                    scheduleNormalize(configFile);
                }
            };
            observer.startWatching();
            observers.add(observer);
            scheduleNormalize(configFile);
        }
        Log.i(TAG, "watching " + observers.size() + " MCP config dir(s)");
    }

    public synchronized void stop() {
        if (!running.compareAndSet(true, false)) {
            return;
        }
        for (FileObserver observer : observers) {
            try {
                observer.stopWatching();
            } catch (Throwable ignored) {
            }
        }
        observers.clear();
        if (executor != null) {
            executor.shutdownNow();
            executor = null;
        }
    }

    private void scheduleNormalize(final File configFile) {
        ExecutorService exec = this.executor;
        if (exec == null || exec.isShutdown() || !running.get()) {
            return;
        }
        try {
            exec.execute(() -> normalizeOne(configFile));
        } catch (Throwable ignored) {
        }
    }

    private void normalizeOne(File configFile) {
        if (!running.get() || configFile == null || !configFile.isFile()) {
            return;
        }
        File filesDir = appContext.getFilesDir();
        String homePath = filesDir.getAbsolutePath();
        String prefixPath = EnvPaths.prefix(appContext).getAbsolutePath();
        String runtimeBinPath = new File(filesDir, RuntimePaths.BIN_DIR).getAbsolutePath();

        McpConfigNormalizer.Result result;
        writing.set(true);
        try {
            result = McpConfigNormalizer.normalizeFile(
                    configFile, homePath, prefixPath, runtimeBinPath);
        } finally {
            writing.set(false);
        }

        if (result.needsGithubMcpBinary) {
            GithubMcpInstaller.installInBackground(appContext);
        }
    }

    private void addUniqueDir(File candidate) {
        if (candidate == null) {
            return;
        }
        for (File existing : targetDirs) {
            if (existing.equals(candidate)) {
                return;
            }
        }
        targetDirs.add(candidate);
    }
}
