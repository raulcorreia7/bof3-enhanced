package org.bof3.port;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Shared dark-fantasy Material palette, tactile ripple drawables, and view factories
 * for {@link Launcher}.
 */
final class LauncherTheme {
    static final int BG_TOP = Color.parseColor("#0B0F17");
    static final int BG_BOTTOM = Color.parseColor("#162033");
    static final int CARD_BG = Color.parseColor("#172031");
    static final int CARD_ELEVATED = Color.parseColor("#1E2A40");
    static final int CARD_BORDER = Color.parseColor("#2E3E5C");
    static final int ACCENT_GOLD_LIGHT = Color.parseColor("#F0C978");
    static final int ACCENT_GOLD = Color.parseColor("#E2B45A");
    static final int ACCENT_GOLD_DARK = Color.parseColor("#C29036");
    static final int ACCENT_GOLD_FOCUS = Color.parseColor("#F8DC94");
    static final int ACCENT_AZURE = Color.parseColor("#63A6EC");
    static final int OK_EMERALD = Color.parseColor("#4EC284");
    static final int OK_BG = Color.parseColor("#153026");
    static final int OK_BANNER_BG = Color.parseColor("#132A21");
    static final int WARN_AMBER = Color.parseColor("#E8AF52");
    static final int WARN_BG = Color.parseColor("#332813");
    static final int AZURE_BG = Color.parseColor("#16263D");
    static final int GOLD_PILL_BG = Color.parseColor("#2B2415");
    static final int ERR_CRIMSON = Color.parseColor("#E66363");
    static final int ERR_BG = Color.parseColor("#2D1820");
    static final int TEXT_PRIMARY = Color.parseColor("#F5F1E8");
    static final int TEXT_SECONDARY = Color.parseColor("#A7B4CA");
    static final int TEXT_ON_GOLD = Color.parseColor("#131822");
    static final int PROGRESS_TRACK = Color.parseColor("#0E1420");

    private static final int PRIMARY_DISABLED_BG = Color.parseColor("#273145");
    private static final int PRIMARY_DISABLED_TEXT = Color.parseColor("#758299");
    private static final int SECONDARY_TOP = Color.parseColor("#23324B");
    private static final int SECONDARY_BOTTOM = Color.parseColor("#1B263B");
    private static final int SECONDARY_PRESSED_BG = Color.parseColor("#2A3B59");
    private static final int SECONDARY_DISABLED_BG = Color.parseColor("#172030");
    private static final int SECONDARY_DISABLED_TEXT = Color.parseColor("#647188");
    private static final int SECONDARY_BORDER = Color.parseColor("#374A6D");
    private static final int RIPPLE_ON_GOLD = Color.parseColor("#40FFFFFF");
    private static final int RIPPLE_ON_DARK = Color.parseColor("#38E2B45A");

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
        card.setBackground(roundedRect(bg, border, dp(1), dp(16)));
        card.setPadding(padPx, padPx, padPx, padPx);
        card.setElevation(dp(2));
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
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setLetterSpacing(0.08f);
        return tv;
    }

    TextView makePill(String text, int textColor, int bgColor, int strokeColor) {
        TextView tv = new TextView(context);
        tv.setText(text);
        tv.setTextColor(textColor);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.0f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setPadding(dp(10), dp(4), dp(10), dp(4));
        tv.setBackground(roundedRect(bgColor, strokeColor, dp(1), dp(20)));
        return tv;
    }

    Button makePrimaryButton(String label, View.OnClickListener click) {
        Button btn = new Button(context);
        btn.setText(label);
        btn.setAllCaps(false);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16.0f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(new ColorStateList(
            new int[][] {
                new int[] {-android.R.attr.state_enabled},
                new int[] {}
            },
            new int[] {PRIMARY_DISABLED_TEXT, TEXT_ON_GOLD}));
        btn.setBackground(makePrimaryRippleBg(dp(14)));
        btn.setStateListAnimator(null);
        btn.setElevation(dp(4));
        btn.setFocusable(true);
        btn.setMinHeight(dp(56));
        btn.setPadding(dp(16), 0, dp(16), 0);
        btn.setOnClickListener(click);
        return btn;
    }

    Button makeSecondaryButton(String label, View.OnClickListener click) {
        Button btn = new Button(context);
        btn.setText(label);
        btn.setAllCaps(false);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.0f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setTextColor(new ColorStateList(
            new int[][] {
                new int[] {-android.R.attr.state_enabled},
                new int[] {}
            },
            new int[] {SECONDARY_DISABLED_TEXT, TEXT_PRIMARY}));
        btn.setBackground(makeSecondaryRippleBg(dp(12)));
        btn.setStateListAnimator(null);
        btn.setElevation(dp(2));
        btn.setFocusable(true);
        btn.setMinHeight(dp(48));
        btn.setPadding(dp(12), 0, dp(12), 0);
        btn.setOnClickListener(click);
        return btn;
    }

    Button makeSegmentButton(String label, View.OnClickListener click) {
        Button btn = new Button(context);
        btn.setText(label);
        btn.setAllCaps(false);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        btn.setTypeface(Typeface.DEFAULT_BOLD);
        btn.setStateListAnimator(null);
        btn.setFocusable(true);
        btn.setMinHeight(dp(44));
        btn.setPadding(dp(6), 0, dp(6), 0);
        btn.setOnClickListener(click);
        styleSegment(btn, false);
        return btn;
    }

    void styleSegment(Button button, boolean selected) {
        if (selected) {
            button.setTextColor(TEXT_ON_GOLD);
            button.setBackground(makePrimaryRippleBg(dp(10)));
            button.setElevation(button.isEnabled() ? dp(2) : 0f);
        } else {
            button.setTextColor(TEXT_PRIMARY);
            button.setBackground(makeSecondaryRippleBg(dp(10)));
            button.setElevation(0f);
        }
    }

    private Drawable makePrimaryRippleBg(int radiusPx) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled},
            roundedRect(PRIMARY_DISABLED_BG, CARD_BORDER, dp(1), radiusPx));
        states.addState(new int[] {android.R.attr.state_focused},
            gradientRect(ACCENT_GOLD_LIGHT, ACCENT_GOLD, Color.WHITE, dp(2), radiusPx));
        states.addState(new int[] {android.R.attr.state_pressed},
            gradientRect(ACCENT_GOLD, ACCENT_GOLD_DARK, ACCENT_GOLD_FOCUS, dp(2), radiusPx));
        states.addState(new int[] {},
            gradientRect(ACCENT_GOLD_LIGHT, ACCENT_GOLD_DARK, ACCENT_GOLD_DARK, dp(1), radiusPx));
        GradientDrawable mask = roundedRect(Color.WHITE, Color.TRANSPARENT, 0, radiusPx);
        return new RippleDrawable(ColorStateList.valueOf(RIPPLE_ON_GOLD), states, mask);
    }

    private Drawable makeSecondaryRippleBg(int radiusPx) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled},
            roundedRect(SECONDARY_DISABLED_BG, CARD_BORDER, dp(1), radiusPx));
        states.addState(new int[] {android.R.attr.state_focused},
            roundedRect(SECONDARY_PRESSED_BG, ACCENT_GOLD_FOCUS, dp(2), radiusPx));
        states.addState(new int[] {android.R.attr.state_pressed},
            roundedRect(SECONDARY_PRESSED_BG, ACCENT_GOLD, dp(1), radiusPx));
        states.addState(new int[] {},
            gradientRect(SECONDARY_TOP, SECONDARY_BOTTOM, SECONDARY_BORDER, dp(1), radiusPx));
        GradientDrawable mask = roundedRect(Color.WHITE, Color.TRANSPARENT, 0, radiusPx);
        return new RippleDrawable(ColorStateList.valueOf(RIPPLE_ON_DARK), states, mask);
    }

    Drawable makeProgressDrawable() {
        GradientDrawable track = roundedRect(PROGRESS_TRACK, CARD_BORDER, dp(1), dp(6));
        GradientDrawable fill = gradientRect(
            ACCENT_GOLD_LIGHT, ACCENT_GOLD_DARK, Color.TRANSPARENT, 0, dp(6));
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

    static GradientDrawable gradientRect(int top, int bottom, int stroke,
                                         int strokePx, int radiusPx) {
        GradientDrawable d = new GradientDrawable(
            GradientDrawable.Orientation.TOP_BOTTOM, new int[] {top, bottom});
        d.setCornerRadius(radiusPx);
        if (strokePx > 0) {
            d.setStroke(strokePx, stroke);
        }
        return d;
    }

    void setButtonEnabled(Button button, boolean enabled, int elevationDp) {
        button.setEnabled(enabled);
        button.setAlpha(enabled ? 1.0f : 0.58f);
        button.setElevation(enabled ? dp(elevationDp) : 0f);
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
