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
    readonly property color primary: dark ? "#A9C7FF" : "#2563EB"
    readonly property color primaryOn: dark ? "#10233F" : "#FFFFFF"
    readonly property color primaryContainer: dark ? "#23406B" : "#DBEAFE"
    readonly property color primaryContainerOn: dark ? "#D8E4FF" : "#1E3A8A"
    readonly property color primaryDark: dark ? "#8FB8F5" : "#1D4ED8"

    // ── Secondary / tertiary ───────────────────────────────────────────────
    readonly property color secondary: dark ? "#8FD3C3" : "#0F766E"
    readonly property color secondaryOn: dark ? "#0B2B26" : "#FFFFFF"
    readonly property color secondaryContainer: dark ? "#1B3B36" : "#CCFBF1"
    readonly property color secondaryContainerOn: dark ? "#C8F4EA" : "#134E4A"
    readonly property color tertiary: dark ? "#C7B8F5" : "#6D28D9"
    readonly property color tertiaryOn: dark ? "#261B45" : "#FFFFFF"
    readonly property color tertiaryContainer: dark ? "#3A2B5E" : "#EDE9FE"
    readonly property color tertiaryContainerOn: dark ? "#EDE9FE" : "#4C1D95"

    // ── Surfaces and neutrals ──────────────────────────────────────────────
    readonly property color background: dark ? "#0F1318" : "#F6F8FC"
    readonly property color backgroundOn: dark ? "#E6E8EC" : "#0F172A"
    readonly property color surface: dark ? "#151A21" : "#FFFFFF"
    readonly property color surfaceOn: dark ? "#E6E8EC" : "#0F172A"
    readonly property color surfaceVariant: dark ? "#20262E" : "#EEF2F7"
    readonly property color surfaceVariantOn: dark ? "#A8B1BD" : "#52606F"
    readonly property color surfaceContainerLowest: dark ? "#0B0F14" : "#FFFFFF"
    readonly property color surfaceContainerLow: dark ? "#141920" : "#F9FAFD"
    readonly property color surfaceContainer: dark ? "#191F27" : "#F1F4F9"
    readonly property color surfaceContainerHigh: dark ? "#202730" : "#E9EEF6"
    readonly property color surfaceContainerHighest: dark ? "#27303A" : "#E1E7F0"
    readonly property color inverseSurface: dark ? "#E6E8EC" : "#1E293B"
    readonly property color inverseSurfaceOn: dark ? "#1B1F24" : "#F8FAFC"
    readonly property color outline: dark ? "#4A5665" : "#B8C4D4"
    readonly property color outlineVariant: dark ? "#2B333D" : "#DDE4EE"
    readonly property color shadow: "#000000"
    readonly property color scrim: "#99000000"

    // Legacy aliases used throughout the existing pages.
    readonly property color surfaceAlt: surfaceVariant
    readonly property color card: surfaceContainerLow
    readonly property color text: surfaceOn
    readonly property color textMuted: surfaceVariantOn
    readonly property color textOnPrimary: primaryOn
    readonly property color border: outlineVariant
    readonly property color divider: outlineVariant
    readonly property color info: primary

    // ── Status ─────────────────────────────────────────────────────────────
    readonly property color error: dark ? "#F2B8B5" : "#DC2626"
    readonly property color errorOn: dark ? "#601410" : "#FFFFFF"
    readonly property color errorContainer: dark ? "#8C1D18" : "#FEE2E2"
    readonly property color errorContainerOn: dark ? "#F9DEDC" : "#7F1D1D"
    readonly property color success: dark ? "#8FD9A8" : "#15803D"
    readonly property color successContainer: dark ? "#1E4B2D" : "#DCFCE7"
    readonly property color successContainerOn: dark ? "#D6F5DF" : "#14532D"
    readonly property color warning: dark ? "#F3C677" : "#B45309"
    readonly property color warningContainer: dark ? "#5C4218" : "#FEF3C7"
    readonly property color warningContainerOn: dark ? "#FBE7BF" : "#78350F"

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
    readonly property color cardBorder: dark ? "#2B333D" : "#E6ECF5"
    readonly property color softShadow: dark ? "#66000000" : "#152563EB"
    readonly property string displayFont: "Roboto"
}
