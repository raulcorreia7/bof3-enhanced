package org.bof3.port;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Shared dark-fantasy palette and view/drawable factories for {@link Launcher}.
 */
final class LauncherTheme {
    static final int BG_TOP = Color.parseColor("#0D1118");
    static final int BG_BOTTOM = Color.parseColor("#161F2E");
    static final int CARD_BG = Color.parseColor("#192233");
    static final int CARD_ELEVATED = Color.parseColor("#1F2B40");
    static final int CARD_BORDER = Color.parseColor("#2E3D59");
    static final int ACCENT_GOLD = Color.parseColor("#E2B45A");
    static final int ACCENT_GOLD_DARK = Color.parseColor("#C2923B");
    static final int ACCENT_AZURE = Color.parseColor("#5A9CE2");
    static final int OK_EMERALD = Color.parseColor("#4EC284");
    static final int OK_BG = Color.parseColor("#183329");
    static final int OK_BANNER_BG = Color.parseColor("#152B22");
    static final int WARN_AMBER = Color.parseColor("#E5A94C");
    static final int WARN_BG = Color.parseColor("#332915");
    static final int AZURE_BG = Color.parseColor("#17273D");
    static final int ERR_CRIMSON = Color.parseColor("#E05D5D");
    static final int ERR_BG = Color.parseColor("#2C1920");
    static final int TEXT_PRIMARY = Color.parseColor("#F3EFE6");
    static final int TEXT_SECONDARY = Color.parseColor("#9EAAC0");
    static final int TEXT_ON_GOLD = Color.parseColor("#131822");
    static final int PROGRESS_TRACK = Color.parseColor("#0E1420");

    private static final int PRIMARY_DISABLED_BG = Color.parseColor("#2A3346");
    private static final int PRIMARY_DISABLED_TEXT = Color.parseColor("#6D788E");
    private static final int SECONDARY_PRESSED_BG = Color.parseColor("#293854");
    private static final int SECONDARY_DISABLED_BG = Color.parseColor("#18202F");
    private static final int SECONDARY_DISABLED_TEXT = Color.parseColor("#5B667A");

    private final Context context;

    LauncherTheme(Context context) {
        this.context = context;
    }

    int dp(int value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }

    Drawable pageBackground() {
        return new GradientDrawable(
            GradientDrawable.Orientation.TOP_BOTTOM, new int[] {BG_TOP, BG_BOTTOM});
    }

    LinearLayout makeCard(int bg, int border, int padDp) {
        int padPx = dp(padDp);
        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundedRect(bg, border, dp(1), dp(14)));
        card.setPadding(padPx, padPx, padPx, padPx);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(14);
        card.setLayoutParams(lp);
        return card;
    }

    TextView makeSectionTitle(String text) {
        TextView tv = new TextView(context);
        tv.setText(text);
        tv.setTextColor(ACCENT_GOLD);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setLetterSpacing(0.10f);
        return tv;
    }

    Button makePrimaryButton(String label, View.OnClickListener click) {
        Button btn = new Button(context);
        btn.setText(label);
        btn.setAllCaps(false);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(new ColorStateList(
            new int[][] {
                new int[] {-android.R.attr.state_enabled},
                new int[] {}
            },
            new int[] {PRIMARY_DISABLED_TEXT, TEXT_ON_GOLD}));
        btn.setBackground(makeButtonBg(
            ACCENT_GOLD, ACCENT_GOLD_DARK, PRIMARY_DISABLED_BG, Color.WHITE, dp(12)));
        btn.setFocusable(true);
        btn.setOnClickListener(click);
        return btn;
    }

    Button makeSecondaryButton(String label, View.OnClickListener click) {
        Button btn = new Button(context);
        btn.setText(label);
        btn.setAllCaps(false);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.0f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(new ColorStateList(
            new int[][] {
                new int[] {-android.R.attr.state_enabled},
                new int[] {}
            },
            new int[] {SECONDARY_DISABLED_TEXT, TEXT_PRIMARY}));
        btn.setBackground(makeButtonBg(
            CARD_ELEVATED, SECONDARY_PRESSED_BG, SECONDARY_DISABLED_BG, ACCENT_GOLD, dp(10)));
        btn.setFocusable(true);
        btn.setOnClickListener(click);
        return btn;
    }

    Drawable makeButtonBg(int normal, int pressed, int disabled, int focusStroke, int radius) {
        StateListDrawable sld = new StateListDrawable();
        sld.addState(new int[] {-android.R.attr.state_enabled},
            roundedRect(disabled, CARD_BORDER, dp(1), radius));
        sld.addState(new int[] {android.R.attr.state_focused},
            roundedRect(pressed, focusStroke, dp(2), radius));
        sld.addState(new int[] {android.R.attr.state_pressed},
            roundedRect(pressed, focusStroke, dp(1), radius));
        sld.addState(new int[] {},
            roundedRect(normal, CARD_BORDER, dp(1), radius));
        return sld;
    }

    Drawable makeProgressDrawable() {
        GradientDrawable track = roundedRect(PROGRESS_TRACK, CARD_BORDER, dp(1), dp(6));
        GradientDrawable fill = roundedRect(ACCENT_GOLD, Color.TRANSPARENT, 0, dp(6));
        ClipDrawable clip = new ClipDrawable(fill, Gravity.START, ClipDrawable.HORIZONTAL);
        LayerDrawable layers = new LayerDrawable(new Drawable[] {track, clip});
        layers.setId(0, android.R.id.background);
        layers.setId(1, android.R.id.progress);
        return layers;
    }

    static GradientDrawable roundedRect(int fill, int stroke, int strokePx, int radiusPx) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(radiusPx);
        if (strokePx > 0) {
            d.setStroke(strokePx, stroke);
        }
        return d;
    }

    static void setButtonEnabled(Button button, boolean enabled) {
        button.setEnabled(enabled);
        button.setAlpha(enabled ? 1.0f : 0.65f);
    }

    LinearLayout.LayoutParams matchButtonLp(int heightDp, int topMarginDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(heightDp));
        lp.topMargin = dp(topMarginDp);
        return lp;
    }

    LinearLayout.LayoutParams weightedButtonLp(int heightDp, int rightMarginDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(heightDp), 1.0f);
        lp.rightMargin = dp(rightMarginDp);
        return lp;
    }
}
