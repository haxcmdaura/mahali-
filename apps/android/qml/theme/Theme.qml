pragma Singleton

import QtQuick

// One palette, one spacing scale, one type scale. The dark flag is driven by
// the ApplicationWindow's persisted switch so every page recolours together.
QtObject {
    id: theme

    property bool dark: false

    // Brand
    readonly property color primary: dark ? "#60A5FA" : "#2563EB"
    readonly property color primaryDark: dark ? "#3B82F6" : "#1D4ED8"
    readonly property color onPrimary: dark ? "#0B1220" : "#FFFFFF"
    readonly property color secondary: dark ? "#2DD4BF" : "#0F766E"

    // Surfaces
    readonly property color background: dark ? "#0F172A" : "#F3F6FB"
    readonly property color surface: dark ? "#1E293B" : "#FFFFFF"
    readonly property color surfaceAlt: dark ? "#172033" : "#EEF2F7"
    readonly property color card: dark ? "#1E293B" : "#FFFFFF"

    // Text
    readonly property color text: dark ? "#F8FAFC" : "#111827"
    readonly property color textMuted: dark ? "#94A3B8" : "#6B7280"
    readonly property color textOnPrimary: onPrimary

    // Lines and states
    readonly property color border: dark ? "#334155" : "#E2E8F0"
    readonly property color divider: dark ? "#334155" : "#E5E7EB"
    readonly property color error: dark ? "#F87171" : "#DC2626"
    readonly property color success: dark ? "#4ADE80" : "#15803D"
    readonly property color warning: dark ? "#FBBF24" : "#B45309"
    readonly property color info: primary

    // Spacing scale
    readonly property int spacingTiny: 4
    readonly property int spacingSmall: 8
    readonly property int spacingMedium: 16
    readonly property int spacingLarge: 24
    readonly property int spacingXLarge: 32

    // Touch target
    readonly property int touchTarget: 48

    // Radii
    readonly property int radiusSmall: 8
    readonly property int radiusMedium: 12
    readonly property int radiusLarge: 16
    readonly property int radiusPill: 999

    // Type scale
    readonly property int fontCaption: 11
    readonly property int fontBody: 14
    readonly property int fontSubtitle: 16
    readonly property int fontTitle: 20
    readonly property int fontHeadline: 24

    readonly property int weightRegular: Font.Normal
    readonly property int weightMedium: Font.Medium
    readonly property int weightBold: Font.Bold

    // Motion
    readonly property int animationFast: 150
    readonly property int animationMedium: 250
}
