package org.bof3.port;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.ProgressBar;
import android.widget.TextView;

import org.bof3.port.enhanced.R;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Declarative Material launcher controller backed by {@link NativeDisc}. */
public final class Launcher extends Activity {
    private static final int PICK_FOLDER = 1;
    private static final int PICK_FILES = 2;
    private static final int[] VK_VERSIONS = {0x00403000, 0x00402000, 0x00401000, 0x00400000};
    private static final String[] VK_NAMES = {"Vulkan 1.3", "Vulkan 1.2", "Vulkan 1.1", "Vulkan 1.0"};
    private static final String[] RENDERER_MODES = {"vulkan", "opengles", "auto", "software"};
    private static final String UPDATE_API_URL =
        "https://api.github.com/repos/raulcorreia7/bof3-enhanced/releases/latest";
    private static final String UPDATE_RELEASE_PREFIX =
        "https://github.com/raulcorreia7/bof3-enhanced/releases/tag/";
    private static final String PREF_DISMISSED_UPDATE = "dismissed_update_tag";
    private static final int UPDATE_TIMEOUT_MS = 4000;
    private static final int UPDATE_MAX_BYTES = 16384;
    private static final Pattern TAG_NAME_PATTERN =
        Pattern.compile("\"tag_name\"\\s*:\\s*\"([vV]?[0-9A-Za-z.+-]+)\"");

    private SharedPreferences prefs;
    private String selectedRenderer = "auto";
    private String gpuVulkanLabel;
    private ExecutorService worker;
    private ExecutorService updateExecutor;
    private Future<?> activeTask;
    private final AtomicBoolean cancelled = new AtomicBoolean(false);
    private boolean busy, bannerIsError, updateBannerActive;
    private String busyTitle = "", busyDetail = "", bannerMessage;
    private String updateBannerTag, updateBannerUrl;
    private int busyPercent;

    private TextView statusBadge, statusSummary, tracksValue, sizeValue, savesValue, modsValue;
    private TextView discDesc, gpuBadge, rendererNote, progressHeading, progressDetail, bannerTitle, bannerBody;
    private Button launchBtn, settingsBtn, modsBtn, savesBtn, folderBtn, filesBtn, verifyBtn, replaceBtn, cancelBtn;
    private Button[] rendererBtns;
    private View discCard, maintRow, progressCard, bannerCard;
    private ProgressBar progressBar;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        setContentView(R.layout.activity_launcher);
        prefs = getSharedPreferences(Game.PREFS_NAME, MODE_PRIVATE);
        gpuVulkanLabel = probeVulkan();
        String stored = prefs.getString(Game.PREF_RENDERER, null);
        selectedRenderer = stored != null ? NativeDisc.sanitizeRenderer(stored)
            : NativeDisc.defaultRenderer(gpuVulkanLabel != null);
        worker = Executors.newSingleThreadExecutor();
        updateExecutor = Executors.newSingleThreadExecutor();
        configureEdgeToEdge();
        bindViews();
        refreshState();
        checkForLatestReleaseAsync();
    }

    @Override protected void onResume() { super.onResume(); if (!busy) refreshState(); }

    @Override protected void onDestroy() {
        cancelled.set(true);
        if (activeTask != null) activeTask.cancel(true);
        if (worker != null) worker.shutdownNow();
        if (updateExecutor != null) updateExecutor.shutdownNow();
        super.onDestroy();
    }

    private void configureEdgeToEdge() {
        Window window = getWindow();
        if (window != null && Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams p = window.getAttributes();
            p.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            window.setAttributes(p);
        }
        View scroll = findViewById(R.id.root_scroll);
        View container = findViewById(R.id.content_container);
        int basePad = getResources().getDimensionPixelSize(R.dimen.page_padding);
        scroll.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets sys = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                container.setPadding(basePad + sys.left, basePad + sys.top, basePad + sys.right, basePad + sys.bottom);
            } else {
                container.setPadding(basePad + insets.getSystemWindowInsetLeft(),
                    basePad + insets.getSystemWindowInsetTop(),
                    basePad + insets.getSystemWindowInsetRight(),
                    basePad + insets.getSystemWindowInsetBottom());
            }
            return insets;
        });
        scroll.requestApplyInsets();
    }

    private void bindViews() {
        statusBadge = findViewById(R.id.status_badge);
        statusSummary = findViewById(R.id.status_summary);
        tracksValue = findViewById(R.id.tracks_value);
        sizeValue = findViewById(R.id.size_value);
        savesValue = findViewById(R.id.saves_value);
        modsValue = findViewById(R.id.mods_value);
        discCard = findViewById(R.id.disc_card);
        discDesc = findViewById(R.id.disc_desc);
        maintRow = findViewById(R.id.maint_row);
        gpuBadge = findViewById(R.id.gpu_badge);
        rendererNote = findViewById(R.id.renderer_note);
        progressCard = findViewById(R.id.progress_card);
        progressHeading = findViewById(R.id.progress_heading);
        progressDetail = findViewById(R.id.progress_detail);
        progressBar = findViewById(R.id.progress_bar);
        bannerCard = findViewById(R.id.banner_card);
        bannerTitle = findViewById(R.id.banner_title);
        bannerBody = findViewById(R.id.banner_body);

        launchBtn = findViewById(R.id.launch_button);
        settingsBtn = findViewById(R.id.settings_button);
        modsBtn = findViewById(R.id.mods_button);
        savesBtn = findViewById(R.id.saves_button);
        folderBtn = findViewById(R.id.pick_folder_button);
        filesBtn = findViewById(R.id.pick_files_button);
        verifyBtn = findViewById(R.id.verify_button);
        replaceBtn = findViewById(R.id.replace_button);
        cancelBtn = findViewById(R.id.cancel_button);
        rendererBtns = new Button[] {
            findViewById(R.id.renderer_vulkan_button),
            findViewById(R.id.renderer_opengles_button),
            findViewById(R.id.renderer_auto_button),
            findViewById(R.id.renderer_software_button)
        };

        launchBtn.setOnClickListener(v -> openGame(null));
        settingsBtn.setOnClickListener(v -> openGame("settings"));
        modsBtn.setOnClickListener(v -> openGame("mods"));
        savesBtn.setOnClickListener(v -> openGame("saves"));
        folderBtn.setOnClickListener(v -> startFolderPicker());
        filesBtn.setOnClickListener(v -> startFilesPicker(false));
        replaceBtn.setOnClickListener(v -> startFolderPicker());
        verifyBtn.setOnClickListener(v -> startVerify());
        cancelBtn.setOnClickListener(v -> {
            cancelled.set(true);
            if (activeTask != null) activeTask.cancel(true);
            busyDetail = getString(R.string.msg_cancelling);
            refreshState();
        });
        for (int i = 0; i < RENDERER_MODES.length; i++) {
            final String mode = RENDERER_MODES[i];
            rendererBtns[i].setOnClickListener(v -> {
                selectedRenderer = NativeDisc.sanitizeRenderer(mode);
                prefs.edit().putString(Game.PREF_RENDERER, selectedRenderer).apply();
                refreshRenderer();
            });
        }
    }

    private void refreshState() {
        NativeDisc.Status disc = NativeDisc.inspect(getFilesDir());
        tracksValue.setText(disc.presentTracks + "/" + disc.totalTracks);
        sizeValue.setText(NativeDisc.formatSize(disc.installed ? disc.installedBytes : disc.expectedBytes));
        savesValue.setText(String.valueOf(disc.saveCount));
        modsValue.setText(String.valueOf(disc.modCount));
        statusSummary.setText(disc.summary);
        applyBadge(disc);

        discDesc.setText(disc.installed
            ? getString(R.string.disc_desc_installed, disc.formatLabel, disc.primaryName)
            : getString(R.string.disc_desc_empty));
        discCard.setBackgroundResource(disc.installed ? R.drawable.bg_card : R.drawable.bg_card_accent);

        boolean canLaunch = disc.installed && !busy;
        launchBtn.setText(disc.installed ? R.string.btn_play : R.string.btn_select_disc_to_play);
        for (Button b : new Button[] {launchBtn, settingsBtn, modsBtn, savesBtn}) b.setEnabled(canLaunch);
        folderBtn.setEnabled(!busy);
        filesBtn.setEnabled(!busy);
        verifyBtn.setEnabled(disc.presentTracks > 0 && !busy);
        replaceBtn.setEnabled(disc.presentTracks > 0 && !busy);
        maintRow.setVisibility(disc.presentTracks > 0 ? View.VISIBLE : View.GONE);
        refreshRenderer();

        progressCard.setVisibility(busy ? View.VISIBLE : View.GONE);
        if (busy) {
            progressHeading.setText(busyTitle);
            progressDetail.setText(busyDetail);
            progressBar.setProgress(busyPercent);
            cancelBtn.setEnabled(!cancelled.get());
        }
        applyBanner();
    }

    private void applyBadge(NativeDisc.Status disc) {
        if (disc.redumpExact || disc.installed) {
            statusBadge.setText(disc.redumpExact ? R.string.badge_redump_verified : R.string.badge_disc_ready);
            statusBadge.setTextColor(getColor(R.color.ok_emerald));
            statusBadge.setBackgroundResource(R.drawable.bg_badge_ok);
        } else if (disc.presentTracks > 0) {
            statusBadge.setText(R.string.badge_check_needed);
            statusBadge.setTextColor(getColor(R.color.warn_amber));
            statusBadge.setBackgroundResource(R.drawable.bg_badge_warn);
        } else {
            statusBadge.setText(R.string.badge_setup_needed);
            statusBadge.setTextColor(getColor(R.color.accent_azure));
            statusBadge.setBackgroundResource(R.drawable.bg_badge_info);
        }
    }

    private void refreshRenderer() {
        if (gpuVulkanLabel != null) {
            gpuBadge.setText(getString(R.string.badge_vulkan_ready, gpuVulkanLabel.toUpperCase(Locale.ROOT)));
            gpuBadge.setTextColor(getColor(R.color.ok_emerald));
            gpuBadge.setBackgroundResource(R.drawable.bg_badge_ok);
        } else {
            gpuBadge.setText(R.string.badge_no_vulkan);
            gpuBadge.setTextColor(getColor(R.color.warn_amber));
            gpuBadge.setBackgroundResource(R.drawable.bg_badge_warn);
        }
        for (int i = 0; i < RENDERER_MODES.length; i++) {
            boolean sel = RENDERER_MODES[i].equals(selectedRenderer);
            rendererBtns[i].setBackgroundResource(sel ? R.drawable.btn_pill_selected : R.drawable.btn_pill);
            rendererBtns[i].setTextColor(getColor(sel ? R.color.text_on_gold : R.color.text_primary));
            rendererBtns[i].setEnabled(!busy);
        }
        int noteRes = "software".equals(selectedRenderer) ? R.string.renderer_note_software
            : "opengles".equals(selectedRenderer) ? R.string.renderer_note_opengles
            : "auto".equals(selectedRenderer) ? R.string.renderer_note_auto
            : R.string.renderer_note_vulkan;
        rendererNote.setText(noteRes);
    }

    private void applyBanner() {
        if (bannerMessage != null && !bannerMessage.isEmpty()) {
            bannerCard.setVisibility(View.VISIBLE);
            bannerCard.setBackgroundResource(bannerIsError ? R.drawable.bg_banner_err : R.drawable.bg_banner_ok);
            bannerTitle.setText(bannerIsError ? R.string.banner_error_title : R.string.banner_ok_title);
            bannerTitle.setTextColor(getColor(bannerIsError ? R.color.err_crimson : R.color.ok_emerald));
            bannerBody.setText(bannerMessage);
            bannerCard.setOnClickListener(null);
            bannerCard.setOnLongClickListener(null);
            return;
        }
        if (updateBannerActive && updateBannerTag != null && isAllowedReleaseUrl(updateBannerUrl)) {
            bannerCard.setVisibility(View.VISIBLE);
            bannerCard.setBackgroundResource(R.drawable.bg_badge_info);
            bannerTitle.setText("Update available: " + updateBannerTag);
            bannerTitle.setTextColor(getColor(R.color.accent_azure));
            bannerBody.setText("Tap to open the verified GitHub release page. Hold to dismiss.");
            bannerCard.setOnClickListener(v -> openVerifiedReleaseUrl(updateBannerUrl));
            bannerCard.setOnLongClickListener(v -> {
                dismissUpdateBanner();
                return true;
            });
            return;
        }
        bannerCard.setVisibility(View.GONE);
        bannerCard.setOnClickListener(null);
        bannerCard.setOnLongClickListener(null);
    }

    private void dismissUpdateBanner() {
        if (updateBannerTag != null) {
            prefs.edit().putString(PREF_DISMISSED_UPDATE, updateBannerTag).apply();
        }
        updateBannerActive = false;
        applyBanner();
    }

    private void openVerifiedReleaseUrl(String url) {
        if (!isAllowedReleaseUrl(url)) return;
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException ignored) {
            // Leave the launcher usable if no browser handler is installed.
        }
    }

    private void checkForLatestReleaseAsync() {
        if (updateExecutor == null) return;
        final String currentVersion = currentAppVersion();
        updateExecutor.execute(() -> {
            String tag = fetchLatestReleaseTag();
            if (tag == null || tag.isEmpty()) return;
            String dismissed = prefs.getString(PREF_DISMISSED_UPDATE, "");
            if (tag.equals(dismissed) || compareVersions(tag, currentVersion) <= 0) return;
            String url = UPDATE_RELEASE_PREFIX + tag;
            if (!isAllowedReleaseUrl(url)) return;
            runOnUiThread(() -> {
                if (isDestroyed() || isFinishing()) return;
                updateBannerTag = tag;
                updateBannerUrl = url;
                updateBannerActive = true;
                applyBanner();
            });
        });
    }

    private String currentAppVersion() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            return info != null && info.versionName != null ? info.versionName : "0.0.0";
        } catch (PackageManager.NameNotFoundException | RuntimeException e) {
            return "0.0.0";
        }
    }

    private String fetchLatestReleaseTag() {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(UPDATE_API_URL).openConnection();
            conn.setRequestMethod("GET");
            conn.setConnectTimeout(UPDATE_TIMEOUT_MS);
            conn.setReadTimeout(UPDATE_TIMEOUT_MS);
            conn.setRequestProperty("Accept", "application/vnd.github+json");
            if (conn.getResponseCode() != HttpURLConnection.HTTP_OK) return null;
            String body = readBoundedBody(conn.getInputStream());
            Matcher m = TAG_NAME_PATTERN.matcher(body);
            return m.find() ? m.group(1) : null;
        } catch (IOException | RuntimeException e) {
            return null;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private static String readBoundedBody(InputStream in) throws IOException {
        if (in == null) return "";
        StringBuilder sb = new StringBuilder();
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            char[] buf = new char[1024];
            int total = 0;
            int read;
            while ((read = reader.read(buf)) > 0 && total < UPDATE_MAX_BYTES) {
                int take = Math.min(read, UPDATE_MAX_BYTES - total);
                sb.append(buf, 0, take);
                total += take;
            }
        }
        return sb.toString();
    }

    private static boolean isAllowedReleaseUrl(String url) {
        return url != null && url.startsWith(UPDATE_RELEASE_PREFIX)
            && !url.contains("..") && !url.contains("?") && !url.contains("#");
    }

    private static int compareVersions(String lhs, String rhs) {
        String[] a = stripPrefix(lhs).split("\\.");
        String[] b = stripPrefix(rhs).split("\\.");
        int n = Math.max(a.length, b.length);
        for (int i = 0; i < n; i++) {
            int av = i < a.length ? parseLeadingInt(a[i]) : 0;
            int bv = i < b.length ? parseLeadingInt(b[i]) : 0;
            if (av != bv) return Integer.compare(av, bv);
        }
        return 0;
    }

    private static String stripPrefix(String v) {
        if (v == null) return "0";
        String trimmed = v.trim();
        return (trimmed.startsWith("v") || trimmed.startsWith("V")) ? trimmed.substring(1) : trimmed;
    }

    private static int parseLeadingInt(String part) {
        int value = 0;
        for (int i = 0; i < part.length(); i++) {
            char c = part.charAt(i);
            if (c < '0' || c > '9') break;
            value = (value * 10) + (c - '0');
        }
        return value;
    }

    private String probeVulkan() {
        PackageManager pm = getPackageManager();
        if (pm == null || Build.VERSION.SDK_INT < 24) return null;
        for (int i = 0; i < VK_VERSIONS.length; i++) {
            if (pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VK_VERSIONS[i])) {
                return VK_NAMES[i];
            }
        }
        return pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_LEVEL) ? "Vulkan" : null;
    }

    private void openGame(String menu) {
        if (busy || !NativeDisc.inspect(getFilesDir()).installed) return;
        Intent intent = new Intent(this, Game.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        intent.putExtra(Game.EXTRA_RENDERER, selectedRenderer);
        if (menu != null) intent.putExtra(Game.EXTRA_OPEN_MENU, menu);
        startActivity(intent);
    }

    private void startFolderPicker() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION).putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        try { startActivityForResult(i, PICK_FOLDER); } catch (ActivityNotFoundException e) { startFilesPicker(true); }
    }

    private void startFilesPicker(boolean fallback) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true).putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        try {
            startActivityForResult(i, PICK_FILES);
            if (fallback) { bannerMessage = getString(R.string.msg_no_folder_picker); bannerIsError = false; applyBanner(); }
        } catch (ActivityNotFoundException e) {
            bannerMessage = getString(R.string.msg_no_file_picker); bannerIsError = true; applyBanner();
        }
    }

    private void startVerify() {
        if (busy) return;
        runTask(getString(R.string.msg_task_verify), () -> {
            NativeDisc.Status s = NativeDisc.verify(getFilesDir(), progress("Verifying"));
            return s.redumpExact ? getString(R.string.msg_verify_redump_ok, s.totalTracks)
                : getString(R.string.msg_verify_custom_ok, s.primaryName, NativeDisc.formatSize(s.installedBytes));
        }, "Disc verification failed");
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null || busy) return;
        if (req == PICK_FOLDER && data.getData() != null) {
            Uri tree = data.getData();
            runTask(getString(R.string.msg_task_import_folder), () -> {
                NativeDisc.Status s = SafPicker.importTree(getFilesDir(), getContentResolver(), tree, progress("Importing"));
                return importSummary(s);
            }, "Could not import the disc folder");
        } else if (req == PICK_FILES) {
            List<Uri> uris = SafPicker.extractSelectedUris(data);
            if (uris.isEmpty()) return;
            runTask(getString(R.string.msg_task_import_files), () -> {
                NativeDisc.Status s = SafPicker.importFiles(getFilesDir(), getContentResolver(), uris, progress("Importing"));
                return importSummary(s);
            }, "Could not import the selected files");
        }
    }

    private interface TaskBody { String run() throws IOException; }

    private void runTask(String title, TaskBody body, String errPrefix) {
        busy = true; busyTitle = title; busyDetail = getString(R.string.msg_preparing);
        busyPercent = 0; bannerMessage = null; bannerIsError = false; cancelled.set(false);
        refreshState();
        activeTask = worker.submit(() -> {
            String msg; boolean err = false;
            try { msg = body.run(); }
            catch (IOException | RuntimeException e) {
                err = true;
                String em = e.getMessage();
                msg = (em != null && em.toLowerCase(Locale.ROOT).contains("cancel"))
                    ? getString(R.string.msg_cancelled)
                    : errPrefix + (em == null || em.trim().isEmpty() ? "." : ": " + em);
            }
            final String out = msg; final boolean isErr = err;
            runOnUiThread(() -> {
                if (isDestroyed() || isFinishing()) return;
                busy = false; activeTask = null; bannerMessage = out; bannerIsError = isErr;
                refreshState();
            });
        });
    }

    private String importSummary(NativeDisc.Status s) {
        String sz = NativeDisc.formatSize(s.installedBytes);
        return s.redumpExact ? getString(R.string.msg_import_redump_ok, sz)
            : getString(R.string.msg_import_custom_ok, s.formatLabel, s.primaryName, sz);
    }

    private NativeDisc.Progress progress(String verb) {
        return new NativeDisc.Progress() {
            @Override public void onProgress(int idx, int count, String name, long done, long total) {
                int permille = total > 0L ? (int) Math.min(1000L, Math.max(0L, (done * 1000L) / total)) : 0;
                String detail = total > 0L
                    ? verb + " " + idx + "/" + count + " · " + name + "\n" + NativeDisc.formatSize(done)
                        + " / " + NativeDisc.formatSize(total) + " (" + (permille / 10) + "%)"
                    : verb + " " + idx + "/" + count + " · " + name + "\n" + NativeDisc.formatSize(done);
                runOnUiThread(() -> {
                    if (isDestroyed() || isFinishing() || !busy) return;
                    busyPercent = permille; busyDetail = detail;
                    progressBar.setIndeterminate(total <= 0L);
                    progressBar.setProgress(permille);
                    progressDetail.setText(detail);
                });
            }
            @Override public boolean isCancelled() { return cancelled.get(); }
        };
    }
}
