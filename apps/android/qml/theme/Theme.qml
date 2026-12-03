pragma Singleton

import QtQuick

// Material Design 3 token set for the phone app. The legacy token names
// (surface/text/fontBody/...) are kept as aliases so every existing page keeps
// compiling while new pages and components use the fuller M3 roles.
QtObject {
    id: theme

    property bool dark: false

    // ── Brand / primary ────────────────────────────────────────────────────
    // A vivid blue pulled toward the navy in logo.jpg, with M3 container roles
    // for filled surfaces and active states.
    readonly property color primary: dark ? "#93C5FD" : "#2563EB"
    readonly property color onPrimary: dark ? "#0B1220" : "#FFFFFF"
    readonly property color primaryContainer: dark ? "#1E3A8A" : "#DBEAFE"
    readonly property color onPrimaryContainer: dark ? "#DBEAFE" : "#1E3A8A"
    readonly property color primaryDark: dark ? "#60A5FA" : "#1D4ED8"

    // ── Secondary / tertiary ───────────────────────────────────────────────
    readonly property color secondary: dark ? "#5EEAD4" : "#0F766E"
    readonly property color onSecondary: dark ? "#042F2E" : "#FFFFFF"
    readonly property color secondaryContainer: dark ? "#134E4A" : "#CCFBF1"
    readonly property color onSecondaryContainer: dark ? "#CCFBF1" : "#134E4A"
    readonly property color tertiary: dark ? "#C4B5FD" : "#6D28D9"
    readonly property color onTertiary: dark ? "#1E1B4B" : "#FFFFFF"
    readonly property color tertiaryContainer: dark ? "#4C1D95" : "#EDE9FE"
    readonly property color onTertiaryContainer: dark ? "#EDE9FE" : "#4C1D95"

    // ── Surfaces and neutrals ──────────────────────────────────────────────
    readonly property color background: dark ? "#080F1C" : "#F6F8FC"
    readonly property color onBackground: dark ? "#E8EEF8" : "#0F172A"
    readonly property color surface: dark ? "#111827" : "#FFFFFF"
    readonly property color onSurface: dark ? "#F1F5F9" : "#0F172A"
    readonly property color surfaceVariant: dark ? "#1E293B" : "#EEF2F7"
    readonly property color onSurfaceVariant: dark ? "#A8B3C4" : "#52606F"
    readonly property color surfaceContainerLowest: dark ? "#0B1220" : "#FFFFFF"
    readonly property color surfaceContainerLow: dark ? "#111C2E" : "#F9FAFD"
    readonly property color surfaceContainer: dark ? "#162235" : "#F1F4F9"
    readonly property color surfaceContainerHigh: dark ? "#1C2A40" : "#E9EEF6"
    readonly property color surfaceContainerHighest: dark ? "#243349" : "#E1E7F0"
    readonly property color inverseSurface: dark ? "#E8EEF8" : "#1E293B"
    readonly property color inverseOnSurface: dark ? "#111827" : "#F8FAFC"
    readonly property color outline: dark ? "#46556C" : "#B8C4D4"
    readonly property color outlineVariant: dark ? "#2A3850" : "#DDE4EE"
    readonly property color shadow: "#000000"
    readonly property color scrim: "#99000000"

    // Legacy aliases used throughout the existing pages.
    readonly property color surfaceAlt: surfaceVariant
    readonly property color card: surfaceContainerLow
    readonly property color text: onSurface
    readonly property color textMuted: onSurfaceVariant
    readonly property color textOnPrimary: onPrimary
    readonly property color border: outlineVariant
    readonly property color divider: outlineVariant
    readonly property color info: primary

    // ── Status ─────────────────────────────────────────────────────────────
    readonly property color error: dark ? "#FCA5A5" : "#DC2626"
    readonly property color onError: dark ? "#450A0A" : "#FFFFFF"
    readonly property color errorContainer: dark ? "#7F1D1D" : "#FEE2E2"
    readonly property color onErrorContainer: dark ? "#FEE2E2" : "#7F1D1D"
    readonly property color success: dark ? "#86EFAC" : "#15803D"
    readonly property color successContainer: dark ? "#14532D" : "#DCFCE7"
    readonly property color onSuccessContainer: dark ? "#DCFCE7" : "#14532D"
    readonly property color warning: dark ? "#FDE68A" : "#B45309"
    readonly property color warningContainer: dark ? "#78350F" : "#FEF3C7"
    readonly property color onWarningContainer: dark ? "#FEF3C7" : "#78350F"

    // ── Spacing ────────────────────────────────────────────────────────────
    readonly property int spacingTiny: 4
    readonly property int spacingSmall: 8
    readonly property int spacingMedium: 16
    readonly property int spacingLarge: 24
    readonly property int spacingXLarge: 32
    readonly property int touchTarget: 48

    // ── Shapes ─────────────────────────────────────────────────────────────
    readonly property int radiusExtraSmall: 4
    readonly property int radiusSmall: 8
    readonly property int radiusMedium: 12
    readonly property int radiusLarge: 16
    readonly property int radiusExtraLarge: 24
    readonly property int radiusPill: 999

    // ── Type scale (M3) ────────────────────────────────────────────────────
    readonly property int fontDisplayLarge: 57
    readonly property int fontDisplayMedium: 45
    readonly property int fontDisplaySmall: 36
    readonly property int fontHeadlineLarge: 32
    readonly property int fontHeadlineMedium: 28
    readonly property int fontHeadlineSmall: 24
    readonly property int fontTitleLarge: 22
    readonly property int fontTitleMedium: 16
    readonly property int fontTitleSmall: 14
    readonly property int fontBodyLarge: 16
    readonly property int fontBodyMedium: 14
    readonly property int fontBodySmall: 12
    readonly property int fontLabelLarge: 14
    readonly property int fontLabelMedium: 12
    readonly property int fontLabelSmall: 11

    // Legacy names kept for existing pages.
    readonly property int fontCaption: fontLabelMedium
    readonly property int fontBody: fontBodyMedium
    readonly property int fontSubtitle: fontTitleMedium
    readonly property int fontTitle: fontTitleLarge
    readonly property int fontHeadline: fontHeadlineSmall

    readonly property int weightRegular: Font.Normal
    readonly property int weightMedium: Font.Medium
    readonly property int weightBold: Font.Bold

    // ── Elevation / motion ─────────────────────────────────────────────────
    readonly property int elevation1: 1
    readonly property int elevation2: 3
    readonly property int elevation3: 6
    readonly property int elevation4: 8
    readonly property int elevation5: 12

    readonly property int animationFast: 120
    readonly property int animationMedium: 220
    readonly property int animationSlow: 320

    // ── Reusable effects ───────────────────────────────────────────────────
    readonly property color cardBorder: dark ? outlineVariant : "#E6ECF5"
    readonly property color softShadow: dark ? "#66000000" : "#152563EB"
    readonly property string displayFont: "Roboto"
}
