package org.bof3.port;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ConfigurationInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Responsive dark-fantasy launcher hub for disc import, verification, and quick menu shortcuts.
 */
public final class Launcher extends Activity {
    private static final int PICK_FOLDER = 1;
    private static final int PICK_FILES = 2;
    private static final int VULKAN_1_0 = 0x00400000;
    private static final int VULKAN_1_1 = 0x00401000;
    private static final int VULKAN_1_2 = 0x00402000;
    private static final int VULKAN_1_3 = 0x00403000;
    private static final int GLES_3_0 = 0x00030000;

    private static final String[] RENDERER_MODES = {"auto", "vulkan", "opengles", "software"};
    private static final String[] RENDERER_LABELS = {"Auto", "Vulkan", "OpenGL ES", "Software"};

    private LauncherTheme theme;
    private SharedPreferences prefs;
    private String selectedRenderer = "auto";
    private String gpuVulkanLabel;
    private String gpuGlesLabel = "Unavailable";
    private int gpuGlesVersion;
    private ExecutorService worker;
    private Future<?> activeTask;
    private final AtomicBoolean cancelled = new AtomicBoolean(false);

    private boolean busy;
    private String busyTitle = "";
    private String busyDetail = "";
    private int busyPercent;
    private String bannerMessage;
    private boolean bannerIsError;
    private boolean layoutReadyState;
    private boolean layoutInitialized;

    private ScrollView rootScroll;
    private LinearLayout contentContainer;
    private LinearLayout primaryCol;
    private LinearLayout secondaryCol;
    private LinearLayout launchCard;
    private LinearLayout shortcutsCard;
    private LinearLayout discCard;
    private LinearLayout rendererCard;
    private LinearLayout maintRow;

    private TextView statusBadge;
    private TextView statusSummary;
    private TextView tracksValue;
    private TextView sizeValue;
    private TextView savesValue;
    private TextView modsValue;
    private Button launchButton;
    private Button settingsButton;
    private Button modsButton;
    private Button savesButton;
    private Button pickFolderButton;
    private Button pickFilesButton;
    private Button verifyButton;
    private Button replaceButton;
    private TextView discDesc;
    private TextView gpuBadge;
    private TextView rendererNote;
    private Button[] rendererButtons;
    private LinearLayout progressCard;
    private TextView progressHeading;
    private TextView progressDetail;
    private ProgressBar progressBar;
    private Button cancelButton;
    private LinearLayout bannerCard;
    private TextView bannerTitle;
    private TextView bannerBody;

    private int insetLeft;
    private int insetTop;
    private int insetRight;
    private int insetBottom;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        theme = new LauncherTheme(this);
        prefs = getSharedPreferences(Game.PREFS_NAME, MODE_PRIVATE);
        selectedRenderer = Disc.sanitizeRendererMode(prefs.getString(Game.PREF_RENDERER, "auto"));
        probeGpuCapabilities();
        worker = Executors.newSingleThreadExecutor();
        configureEdgeToEdge();
        buildUi();
        refreshState();
    }

    @Override protected void onResume() {
        super.onResume();
        if (!busy) {
            refreshState();
        }
    }

    @Override public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        layoutInitialized = false;
        buildUi();
        refreshState();
    }

    @Override protected void onDestroy() {
        cancelled.set(true);
        if (activeTask != null) {
            activeTask.cancel(true);
            activeTask = null;
        }
        if (worker != null) {
            worker.shutdownNow();
            worker = null;
        }
        super.onDestroy();
    }

    private void configureEdgeToEdge() {
        Window window = getWindow();
        if (window == null) {
            return;
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams params = window.getAttributes();
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            window.setAttributes(params);
        } else if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams params = window.getAttributes();
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(params);
            window.getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    private void buildUi() {
        Configuration cfg = getResources().getConfiguration();
        boolean wide = cfg.orientation == Configuration.ORIENTATION_LANDSCAPE
            || cfg.screenWidthDp >= 640;

        rootScroll = new ScrollView(this);
        rootScroll.setBackground(theme.pageBackground());
        rootScroll.setFillViewport(true);
        rootScroll.setClipToPadding(false);

        contentContainer = new LinearLayout(this);
        contentContainer.setOrientation(LinearLayout.VERTICAL);
        contentContainer.setGravity(Gravity.CENTER_HORIZONTAL);
        applyInsetsPadding();

        LinearLayout inner = new LinearLayout(this);
        inner.setOrientation(wide ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        inner.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        int maxW = theme.dp(wide ? 1040 : 580);
        contentContainer.addView(inner, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        inner.post(() -> {
            if (contentContainer.getWidth() > maxW) {
                ViewGroup.LayoutParams lp = inner.getLayoutParams();
                lp.width = maxW;
                inner.setLayoutParams(lp);
            }
        });

        primaryCol = new LinearLayout(this);
        primaryCol.setOrientation(LinearLayout.VERTICAL);
        secondaryCol = new LinearLayout(this);
        secondaryCol.setOrientation(LinearLayout.VERTICAL);

        if (wide) {
            LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.06f);
            leftLp.rightMargin = theme.dp(10);
            LinearLayout.LayoutParams rightLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
            rightLp.leftMargin = theme.dp(10);
            inner.addView(primaryCol, leftLp);
            inner.addView(secondaryCol, rightLp);
        } else {
            LinearLayout.LayoutParams fullLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            inner.addView(primaryCol, fullLp);
            inner.addView(secondaryCol, fullLp);
        }

        primaryCol.addView(buildHeroCard());
        launchCard = buildLaunchCard();
        rendererCard = buildRendererCard();
        progressCard = buildProgressCard();
        bannerCard = buildBannerCard();
        shortcutsCard = buildShortcutsCard();
        discCard = buildDiscCard();

        applyColumnOrder(Disc.inspect(getFilesDir()).installed);

        rootScroll.addView(contentContainer, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        rootScroll.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets sys = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                insetLeft = sys.left;
                insetTop = sys.top;
                insetRight = sys.right;
                insetBottom = sys.bottom;
            } else {
                insetLeft = insets.getSystemWindowInsetLeft();
                insetTop = insets.getSystemWindowInsetTop();
                insetRight = insets.getSystemWindowInsetRight();
                insetBottom = insets.getSystemWindowInsetBottom();
            }
            applyInsetsPadding();
            return insets;
        });
        setContentView(rootScroll);
        rootScroll.requestApplyInsets();
    }

    private void applyColumnOrder(boolean ready) {
        if (layoutInitialized && layoutReadyState == ready) {
            return;
        }
        layoutInitialized = true;
        layoutReadyState = ready;

        detach(launchCard);
        detach(rendererCard);
        detach(progressCard);
        detach(bannerCard);
        detach(shortcutsCard);
        detach(discCard);

        if (ready) {
            primaryCol.addView(launchCard);
            primaryCol.addView(shortcutsCard);
            primaryCol.addView(rendererCard);

            secondaryCol.addView(progressCard);
            secondaryCol.addView(bannerCard);
            secondaryCol.addView(discCard);
        } else {
            primaryCol.addView(discCard);
            primaryCol.addView(launchCard);

            secondaryCol.addView(progressCard);
            secondaryCol.addView(bannerCard);
            secondaryCol.addView(rendererCard);
            secondaryCol.addView(shortcutsCard);
        }
    }

    private static void detach(View view) {
        if (view != null && view.getParent() instanceof ViewGroup) {
            ((ViewGroup) view.getParent()).removeView(view);
        }
    }

    private void applyInsetsPadding() {
        if (contentContainer == null) {
            return;
        }
        int pad = theme.dp(18);
        contentContainer.setPadding(
            pad + insetLeft, pad + insetTop, pad + insetRight, pad + insetBottom);
    }

    private LinearLayout buildHeroCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 18);

        LinearLayout headerRow = new LinearLayout(this);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL);

        View emblem = buildEmblemView();
        LinearLayout.LayoutParams emblemLp = new LinearLayout.LayoutParams(theme.dp(54), theme.dp(54));
        emblemLp.rightMargin = theme.dp(14);
        headerRow.addView(emblem, emblemLp);

        LinearLayout titleCol = new LinearLayout(this);
        titleCol.setOrientation(LinearLayout.VERTICAL);

        TextView title = new TextView(this);
        title.setText(getApplicationInfo().loadLabel(getPackageManager()));
        title.setTextColor(LauncherTheme.TEXT_PRIMARY);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22.0f);
        title.setTypeface(Typeface.SERIF, Typeface.BOLD);
        titleCol.addView(title);

        LinearLayout pillRow = new LinearLayout(this);
        pillRow.setOrientation(LinearLayout.HORIZONTAL);
        pillRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams pillRowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pillRowLp.topMargin = theme.dp(6);

        TextView editionPill = theme.makePill(
            "ENHANCED", LauncherTheme.ACCENT_GOLD_LIGHT,
            LauncherTheme.GOLD_PILL_BG, LauncherTheme.ACCENT_GOLD_DARK);
        LinearLayout.LayoutParams edLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        edLp.rightMargin = theme.dp(8);
        pillRow.addView(editionPill, edLp);

        statusBadge = theme.makePill(
            "SETUP NEEDED", LauncherTheme.ACCENT_AZURE,
            LauncherTheme.AZURE_BG, LauncherTheme.ACCENT_AZURE);
        pillRow.addView(statusBadge);

        titleCol.addView(pillRow, pillRowLp);
        headerRow.addView(titleCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f));
        card.addView(headerRow);

        statusSummary = new TextView(this);
        statusSummary.setTextColor(LauncherTheme.TEXT_SECONDARY);
        statusSummary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.0f);
        statusSummary.setLineSpacing(theme.dp(2), 1.0f);
        LinearLayout.LayoutParams sumLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sumLp.topMargin = theme.dp(12);
        card.addView(statusSummary, sumLp);

        LinearLayout statsRow = new LinearLayout(this);
        statsRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams statsLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        statsLp.topMargin = theme.dp(14);

        tracksValue = addStatTile(statsRow, "TRACKS", true);
        sizeValue = addStatTile(statsRow, "STORAGE", true);
        savesValue = addStatTile(statsRow, "SAVES", true);
        modsValue = addStatTile(statsRow, "MODS", false);
        card.addView(statsRow, statsLp);

        return card;
    }

    private View buildEmblemView() {
        int resId = getResources().getIdentifier("splash_emblem", "drawable", getPackageName());
        if (resId != 0) {
            Drawable drawable = getDrawable(resId);
            if (drawable != null) {
                ImageView iv = new ImageView(this);
                iv.setImageDrawable(drawable);
                iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
                iv.setPadding(theme.dp(5), theme.dp(5), theme.dp(5), theme.dp(5));
                iv.setBackground(LauncherTheme.roundedRect(
                    LauncherTheme.BG_TOP, LauncherTheme.ACCENT_GOLD_DARK,
                    theme.dp(1), theme.dp(14)));
                iv.setContentDescription("Breath of Fire III emblem");
                return iv;
            }
        }
        TextView crest = new TextView(this);
        crest.setText("III");
        crest.setTextColor(LauncherTheme.TEXT_ON_GOLD);
        crest.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20.0f);
        crest.setTypeface(Typeface.SERIF, Typeface.BOLD);
        crest.setGravity(Gravity.CENTER);
        crest.setBackground(LauncherTheme.gradientRect(
            LauncherTheme.ACCENT_GOLD_LIGHT, LauncherTheme.ACCENT_GOLD_DARK,
            LauncherTheme.ACCENT_GOLD_DARK, theme.dp(1), theme.dp(14)));
        return crest;
    }

    private TextView addStatTile(LinearLayout row, String label, boolean hasGap) {
        LinearLayout tile = new LinearLayout(this);
        tile.setOrientation(LinearLayout.VERTICAL);
        tile.setBackground(LauncherTheme.roundedRect(
            LauncherTheme.CARD_ELEVATED, LauncherTheme.CARD_BORDER, theme.dp(1), theme.dp(10)));
        tile.setPadding(theme.dp(10), theme.dp(8), theme.dp(10), theme.dp(8));

        TextView k = new TextView(this);
        k.setText(label);
        k.setTextColor(LauncherTheme.TEXT_SECONDARY);
        k.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        k.setTypeface(Typeface.DEFAULT_BOLD);
        tile.addView(k);

        TextView v = new TextView(this);
        v.setText("-");
        v.setTextColor(LauncherTheme.TEXT_PRIMARY);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.0f);
        v.setTypeface(Typeface.DEFAULT_BOLD);
        tile.addView(v);

        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
        if (hasGap) {
            lp.rightMargin = theme.dp(6);
        }
        row.addView(tile, lp);
        return v;
    }

    private LinearLayout buildLaunchCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 16);
        launchButton = theme.makePrimaryButton("Play Breath of Fire III", v -> openGame(null));
        card.addView(launchButton, theme.matchButtonLp(56, 0));

        TextView hint = new TextView(this);
        hint.setText("Swipe Back or tap Menu in-game for Settings, Mods, Saves, and Pocket Guide. "
            + "Connected controllers hide touch controls automatically.");
        hint.setTextColor(LauncherTheme.TEXT_SECONDARY);
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        hint.setLineSpacing(theme.dp(2), 1.0f);
        LinearLayout.LayoutParams hintLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hintLp.topMargin = theme.dp(10);
        card.addView(hint, hintLp);
        return card;
    }

    private LinearLayout buildShortcutsCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 16);
        card.addView(theme.makeSectionTitle("QUICK LAUNCH"));

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowLp.topMargin = theme.dp(10);

        settingsButton = theme.makeSecondaryButton("Settings", v -> openGame("settings"));
        modsButton = theme.makeSecondaryButton("Mods", v -> openGame("mods"));
        savesButton = theme.makeSecondaryButton("Saves", v -> openGame("saves"));

        row.addView(settingsButton, theme.weightedButtonLp(48, 6));
        row.addView(modsButton, theme.weightedButtonLp(48, 6));
        row.addView(savesButton, theme.weightedButtonLp(48, 0));
        card.addView(row, rowLp);
        return card;
    }

    private LinearLayout buildRendererCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 16);
        card.addView(theme.makeSectionTitle("GRAPHICS & RENDERER"));

        gpuBadge = theme.makePill(
            gpuGlesLabel.toUpperCase(Locale.ROOT), LauncherTheme.ACCENT_AZURE,
            LauncherTheme.AZURE_BG, LauncherTheme.ACCENT_AZURE);
        LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badgeLp.topMargin = theme.dp(10);
        card.addView(gpuBadge, badgeLp);

        LinearLayout pickerRow = new LinearLayout(this);
        pickerRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowLp.topMargin = theme.dp(12);

        rendererButtons = new Button[RENDERER_MODES.length];
        for (int i = 0; i < RENDERER_MODES.length; i++) {
            final String mode = RENDERER_MODES[i];
            Button btn = theme.makeSegmentButton(RENDERER_LABELS[i], v -> selectRenderer(mode));
            rendererButtons[i] = btn;
            int rightGap = i + 1 < RENDERER_MODES.length ? 6 : 0;
            pickerRow.addView(btn, theme.weightedButtonLp(44, rightGap));
        }
        card.addView(pickerRow, rowLp);

        rendererNote = new TextView(this);
        rendererNote.setTextColor(LauncherTheme.TEXT_SECONDARY);
        rendererNote.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        rendererNote.setLineSpacing(theme.dp(2), 1.0f);
        LinearLayout.LayoutParams noteLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        noteLp.topMargin = theme.dp(10);
        card.addView(rendererNote, noteLp);

        return card;
    }

    private LinearLayout buildProgressCard() {
        LinearLayout card = theme.makeCard(
            LauncherTheme.CARD_ELEVATED, LauncherTheme.ACCENT_GOLD, 16);

        progressHeading = new TextView(this);
        progressHeading.setTextColor(LauncherTheme.TEXT_PRIMARY);
        progressHeading.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.0f);
        progressHeading.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(progressHeading);

        progressDetail = new TextView(this);
        progressDetail.setTextColor(LauncherTheme.TEXT_SECONDARY);
        progressDetail.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        LinearLayout.LayoutParams detailLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        detailLp.topMargin = theme.dp(4);
        card.addView(progressDetail, detailLp);

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(1000);
        progressBar.setProgressDrawable(theme.makeProgressDrawable());
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, theme.dp(10));
        barLp.topMargin = theme.dp(12);
        card.addView(progressBar, barLp);

        cancelButton = theme.makeSecondaryButton("Cancel", v -> cancelActiveTask());
        card.addView(cancelButton, theme.matchButtonLp(48, 12));
        return card;
    }

    private LinearLayout buildBannerCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.ERR_BG, LauncherTheme.ERR_CRIMSON, 14);
        bannerTitle = new TextView(this);
        bannerTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.0f);
        bannerTitle.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(bannerTitle);

        bannerBody = new TextView(this);
        bannerBody.setTextColor(LauncherTheme.TEXT_PRIMARY);
        bannerBody.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        bannerBody.setLineSpacing(theme.dp(2), 1.0f);
        LinearLayout.LayoutParams bodyLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bodyLp.topMargin = theme.dp(4);
        card.addView(bannerBody, bodyLp);
        return card;
    }

    private LinearLayout buildDiscCard() {
        LinearLayout card = theme.makeCard(LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, 16);
        card.addView(theme.makeSectionTitle("DISC IMAGE"));

        discDesc = new TextView(this);
        discDesc.setTextColor(LauncherTheme.TEXT_SECONDARY);
        discDesc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        discDesc.setLineSpacing(theme.dp(2), 1.0f);
        LinearLayout.LayoutParams descLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        descLp.topMargin = theme.dp(6);
        card.addView(discDesc, descLp);

        LinearLayout importRow = new LinearLayout(this);
        importRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowLp.topMargin = theme.dp(12);

        pickFolderButton = theme.makeSecondaryButton("Select Folder", v -> startFolderPicker());
        pickFilesButton = theme.makeSecondaryButton("Select Files", v -> startFilesPicker());
        importRow.addView(pickFolderButton, theme.weightedButtonLp(50, 8));
        importRow.addView(pickFilesButton, theme.weightedButtonLp(50, 0));
        card.addView(importRow, rowLp);

        TextView formatHint = new TextView(this);
        formatHint.setText(".cue+.bin · .iso · .bfs · .zip  (also .img; scans folders 3 levels deep)");
        formatHint.setTextColor(LauncherTheme.TEXT_SECONDARY);
        formatHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        LinearLayout.LayoutParams hintLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hintLp.topMargin = theme.dp(8);
        card.addView(formatHint, hintLp);

        maintRow = new LinearLayout(this);
        maintRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams maintLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        maintLp.topMargin = theme.dp(10);

        verifyButton = theme.makeSecondaryButton("Verify", v -> startVerifyInstalled());
        replaceButton = theme.makeSecondaryButton("Replace Disc", v -> startFolderPicker());
        maintRow.addView(verifyButton, theme.weightedButtonLp(48, 8));
        maintRow.addView(replaceButton, theme.weightedButtonLp(48, 0));
        card.addView(maintRow, maintLp);

        return card;
    }

    private void refreshState() {
        Disc.Status disc = Disc.inspect(getFilesDir());
        applyColumnOrder(disc.installed);

        int saveCount = countFiles(new File(getFilesDir(), "saves"), ".mcr", ".sav");
        int modCount = countFiles(new File(getFilesDir(), "mods"), ".pk4");

        tracksValue.setText(disc.presentTracks + "/" + disc.totalTracks);
        sizeValue.setText(disc.installed
            ? Disc.formatMb(disc.installedBytes)
            : Disc.formatMb(disc.expectedBytes));
        savesValue.setText(String.valueOf(saveCount));
        modsValue.setText(String.valueOf(modCount));

        applyStatusBadge(disc);
        statusSummary.setText(disc.summary);

        if (disc.installed) {
            discDesc.setText("Installed (" + disc.formatLabel + "): " + disc.primaryName
                + ". Redump US discs receive exact SHA-1 verification.");
            discCard.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.CARD_BG, LauncherTheme.CARD_BORDER, theme.dp(1), theme.dp(16)));
        } else {
            discDesc.setText("Choose the folder containing your Breath of Fire III disc, "
                + "or select individual files. Exact Redump US dumps are SHA-1 verified automatically.");
            discCard.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.CARD_ELEVATED, LauncherTheme.ACCENT_GOLD, theme.dp(2), theme.dp(16)));
        }

        boolean canLaunch = disc.installed && !busy;
        launchButton.setText(disc.installed ? "Play Breath of Fire III" : "Select a Disc to Play");
        theme.setButtonEnabled(launchButton, canLaunch, 4);
        theme.setButtonEnabled(settingsButton, canLaunch, 2);
        theme.setButtonEnabled(modsButton, canLaunch, 2);
        theme.setButtonEnabled(savesButton, canLaunch, 2);
        theme.setButtonEnabled(pickFolderButton, !busy, 2);
        theme.setButtonEnabled(pickFilesButton, !busy, 2);
        theme.setButtonEnabled(verifyButton, disc.presentTracks > 0 && !busy, 2);
        theme.setButtonEnabled(replaceButton, disc.presentTracks > 0 && !busy, 2);

        maintRow.setVisibility(disc.presentTracks > 0 ? View.VISIBLE : View.GONE);
        refreshRendererCard();

        progressCard.setVisibility(busy ? View.VISIBLE : View.GONE);
        if (busy) {
            progressHeading.setText(busyTitle);
            progressDetail.setText(busyDetail);
            progressBar.setProgress(busyPercent);
            theme.setButtonEnabled(cancelButton, !cancelled.get(), 2);
        }

        applyBanner();
    }

    private void applyStatusBadge(Disc.Status disc) {
        if (disc.redumpExact) {
            statusBadge.setText("REDUMP VERIFIED");
            statusBadge.setTextColor(LauncherTheme.OK_EMERALD);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.OK_BG, LauncherTheme.OK_EMERALD, theme.dp(1), theme.dp(20)));
        } else if (disc.installed) {
            statusBadge.setText("DISC READY");
            statusBadge.setTextColor(LauncherTheme.OK_EMERALD);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.OK_BG, LauncherTheme.OK_EMERALD, theme.dp(1), theme.dp(20)));
        } else if (disc.presentTracks > 0) {
            statusBadge.setText("CHECK NEEDED");
            statusBadge.setTextColor(LauncherTheme.WARN_AMBER);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.WARN_BG, LauncherTheme.WARN_AMBER, theme.dp(1), theme.dp(20)));
        } else {
            statusBadge.setText("SETUP NEEDED");
            statusBadge.setTextColor(LauncherTheme.ACCENT_AZURE);
            statusBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.AZURE_BG, LauncherTheme.ACCENT_AZURE, theme.dp(1), theme.dp(20)));
        }
    }

    private void applyBanner() {
        if (bannerMessage == null || bannerMessage.isEmpty()) {
            bannerCard.setVisibility(View.GONE);
            return;
        }
        bannerCard.setVisibility(View.VISIBLE);
        int accent = bannerIsError ? LauncherTheme.ERR_CRIMSON : LauncherTheme.OK_EMERALD;
        int fill = bannerIsError ? LauncherTheme.ERR_BG : LauncherTheme.OK_BANNER_BG;
        bannerCard.setBackground(LauncherTheme.roundedRect(fill, accent, theme.dp(1), theme.dp(16)));
        bannerTitle.setText(bannerIsError ? "Action needed" : "Complete");
        bannerTitle.setTextColor(accent);
        bannerBody.setText(bannerMessage);
    }

    private void probeGpuCapabilities() {
        PackageManager pm = getPackageManager();
        boolean hasLevel = false;
        boolean has10 = false;
        boolean has11 = false;
        boolean has12 = false;
        boolean has13 = false;
        if (pm != null && Build.VERSION.SDK_INT >= 24) {
            hasLevel = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_LEVEL);
            has10 = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VULKAN_1_0);
            has11 = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VULKAN_1_1);
            has12 = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VULKAN_1_2);
            has13 = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VULKAN_1_3);
        }
        gpuVulkanLabel = Disc.formatVulkanVersion(has13, has12, has11, has10, hasLevel);

        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (am != null) {
            ConfigurationInfo info = am.getDeviceConfigurationInfo();
            if (info != null) {
                gpuGlesVersion = info.reqGlEsVersion;
                gpuGlesLabel = Disc.formatGlEsVersion(gpuGlesVersion);
            }
        }
    }

    private void selectRenderer(String mode) {
        selectedRenderer = Disc.sanitizeRendererMode(mode);
        if (prefs != null) {
            prefs.edit().putString(Game.PREF_RENDERER, selectedRenderer).apply();
        }
        refreshRendererCard();
    }

    private void refreshRendererCard() {
        if (gpuBadge == null || rendererButtons == null || rendererNote == null) {
            return;
        }
        String upperGles = gpuGlesLabel.toUpperCase(Locale.ROOT);
        if (gpuVulkanLabel != null) {
            gpuBadge.setText(gpuVulkanLabel.toUpperCase(Locale.ROOT) + " · " + upperGles);
            gpuBadge.setTextColor(LauncherTheme.OK_EMERALD);
            gpuBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.OK_BG, LauncherTheme.OK_EMERALD, theme.dp(1), theme.dp(20)));
        } else if (gpuGlesVersion >= GLES_3_0) {
            gpuBadge.setText(upperGles + " · NO VULKAN");
            gpuBadge.setTextColor(LauncherTheme.ACCENT_AZURE);
            gpuBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.AZURE_BG, LauncherTheme.ACCENT_AZURE, theme.dp(1), theme.dp(20)));
        } else {
            gpuBadge.setText(upperGles + " · SOFTWARE FALLBACK");
            gpuBadge.setTextColor(LauncherTheme.WARN_AMBER);
            gpuBadge.setBackground(LauncherTheme.roundedRect(
                LauncherTheme.WARN_BG, LauncherTheme.WARN_AMBER, theme.dp(1), theme.dp(20)));
        }

        for (int i = 0; i < RENDERER_MODES.length; i++) {
            Button btn = rendererButtons[i];
            boolean selected = RENDERER_MODES[i].equals(selectedRenderer);
            theme.styleSegment(btn, selected);
            theme.setButtonEnabled(btn, !busy, selected ? 2 : 0);
        }

        if ("vulkan".equals(selectedRenderer)) {
            rendererNote.setText(
                "Vulkan only: enables overlay, widescreen, upscaling, shaders, and motion "
                + "smoothing.");
        } else if ("opengles".equals(selectedRenderer)) {
            rendererNote.setText(
                "Hardware OpenGL ES compatibility mode: native gameplay without Vulkan-only "
                + "post-FX or overlay.");
        } else if ("software".equals(selectedRenderer)) {
            rendererNote.setText(
                "Software rasterizer: maximum compatibility for troubleshooting or older GPUs.");
        } else {
            rendererNote.setText(
                "Auto: prefers Vulkan, falls back to hardware OpenGL ES, then software.");
        }
    }

    private void openGame(String menuTarget) {
        if (busy || !Disc.inspect(getFilesDir()).installed) {
            return;
        }
        Intent intent = new Intent(this, Game.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        intent.putExtra(Game.EXTRA_RENDERER, selectedRenderer);
        if (menuTarget != null) {
            intent.putExtra(Game.EXTRA_OPEN_MENU, menuTarget);
        }
        startActivity(intent);
    }

    private void startFolderPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        intent.putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        try {
            startActivityForResult(intent, PICK_FOLDER);
        } catch (ActivityNotFoundException e) {
            // Devices without a folder picker (such as some Android TV builds) fall back to files.
            startFilesPicker(true);
        }
    }

    private void startFilesPicker() {
        startFilesPicker(false);
    }

    private void startFilesPicker(boolean fromFolderFallback) {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        intent.putExtra(Intent.EXTRA_LOCAL_ONLY, true);
        try {
            startActivityForResult(intent, PICK_FILES);
            if (fromFolderFallback) {
                bannerMessage = "Folder picker is unavailable on this device. "
                    + "Please select your disc files directly.";
                bannerIsError = false;
                applyBanner();
            }
        } catch (ActivityNotFoundException e) {
            bannerMessage = "No file picker app is available on this device.";
            bannerIsError = true;
            applyBanner();
        }
    }

    private void cancelActiveTask() {
        cancelled.set(true);
        if (activeTask != null) {
            activeTask.cancel(true);
        }
        busyDetail = "Cancelling and cleaning up staging files...";
        refreshState();
    }

    private void startVerifyInstalled() {
        if (busy) {
            return;
        }
        beginTask("Verifying installed disc...");
        activeTask = worker.submit(() -> {
            try {
                Disc.Status status = Disc.verifyInstalled(
                    getFilesDir(), progressReporter("Verifying"));
                if (status.redumpExact) {
                    finishTask("All " + DiscIndex.TRACKS.length
                        + " Redump US tracks passed exact size and SHA-1 checks.", false);
                } else {
                    finishTask("Disc integrity check passed for " + status.primaryName
                        + " (" + Disc.formatMb(status.installedBytes) + ").", false);
                }
            } catch (IOException | RuntimeException e) {
                finishTask(friendlyError("Disc verification failed", e), true);
            }
        });
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || busy) {
            return;
        }
        if (request == PICK_FOLDER && data.getData() != null) {
            Uri tree = data.getData();
            beginTask("Importing disc folder...");
            activeTask = worker.submit(() -> {
                try {
                    Disc.Status status = SafDiscSource.installFromTree(
                        getFilesDir(), getContentResolver(), tree, progressReporter("Importing"));
                    finishTask(importSuccessMessage(status), false);
                } catch (IOException | RuntimeException e) {
                    finishTask(friendlyError("Could not import the disc folder", e), true);
                }
            });
        } else if (request == PICK_FILES) {
            List<Uri> uris = SafDiscSource.extractSelectedUris(data);
            if (uris.isEmpty()) {
                return;
            }
            beginTask("Importing selected disc files...");
            activeTask = worker.submit(() -> {
                try {
                    Disc.Status status = SafDiscSource.installFromFiles(
                        getFilesDir(), getContentResolver(), uris, progressReporter("Importing"));
                    finishTask(importSuccessMessage(status), false);
                } catch (IOException | RuntimeException e) {
                    finishTask(friendlyError("Could not import the selected files", e), true);
                }
            });
        }
    }

    private static String importSuccessMessage(Disc.Status status) {
        if (status.redumpExact) {
            return "Redump US disc imported and SHA-1 verified ("
                + Disc.formatMb(status.installedBytes) + "). Ready to play.";
        }
        return status.formatLabel + " disc imported (" + status.primaryName + ", "
            + Disc.formatMb(status.installedBytes) + "). Ready to play.";
    }

    private void beginTask(String title) {
        busy = true;
        busyTitle = title;
        busyDetail = "Preparing files...";
        busyPercent = 0;
        bannerMessage = null;
        bannerIsError = false;
        cancelled.set(false);
        refreshState();
    }

    private void finishTask(String message, boolean isError) {
        runOnUiThread(() -> {
            if (isDestroyed() || isFinishing()) {
                return;
            }
            busy = false;
            activeTask = null;
            bannerMessage = message;
            bannerIsError = isError;
            refreshState();
        });
    }

    private Disc.Progress progressReporter(String verb) {
        return new Disc.Progress() {
            @Override
            public void onProgress(int trackIndex, int trackCount, String trackName,
                                   long bytesDone, long totalBytes) {
                String detail;
                int permille;
                if (totalBytes > 0L) {
                    permille = (int) Math.min(1000L, Math.max(0L, (bytesDone * 1000L) / totalBytes));
                    int pct = permille / 10;
                    detail = verb + " " + trackIndex + "/" + trackCount + " · "
                        + trackName + "\n" + Disc.formatMb(bytesDone) + " / "
                        + Disc.formatMb(totalBytes) + " (" + pct + "%)";
                } else {
                    permille = 0;
                    detail = verb + " " + trackIndex + "/" + trackCount + " · "
                        + trackName + "\n" + Disc.formatMb(bytesDone);
                }
                runOnUiThread(() -> {
                    if (isDestroyed() || isFinishing() || !busy) {
                        return;
                    }
                    busyPercent = permille;
                    busyDetail = detail;
                    progressBar.setIndeterminate(totalBytes <= 0L);
                    progressBar.setProgress(permille);
                    progressDetail.setText(detail);
                });
            }

            @Override
            public boolean isCancelled() {
                return cancelled.get();
            }
        };
    }

    private static int countFiles(File dir, String... suffixes) {
        if (!dir.isDirectory()) {
            return 0;
        }
        File[] files = dir.listFiles();
        if (files == null) {
            return 0;
        }
        int count = 0;
        for (File file : files) {
            if (!file.isFile()) {
                continue;
            }
            String lower = file.getName().toLowerCase(Locale.ROOT);
            for (String suffix : suffixes) {
                if (lower.endsWith(suffix)) {
                    count++;
                    break;
                }
            }
        }
        return count;
    }

    private static String friendlyError(String prefix, Throwable e) {
        String msg = e.getMessage();
        if (msg == null || msg.trim().isEmpty()) {
            return prefix + ". Please try again.";
        }
        if (msg.contains("cancelled")) {
            return "Operation cancelled. Any previously installed disc remains intact.";
        }
        return prefix + ": " + msg;
    }
}
