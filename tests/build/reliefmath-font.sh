#!/bin/sh
# Locate the same CJK font used by the packaged renderer on supported hosts.
reliefmath_text_font() {
    if [ -n "${RELIEFMATH_TEXT_FONT:-}" ]; then
        [ -r "$RELIEFMATH_TEXT_FONT" ] || {
            printf 'Cannot read RELIEFMATH_TEXT_FONT: %s\n' "$RELIEFMATH_TEXT_FONT" >&2
            return 1
        }
        printf '%s\n' "$RELIEFMATH_TEXT_FONT"
        return
    fi
    for font in \
        /usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc \
        /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc; do
        if [ -r "$font" ]; then
            printf '%s\n' "$font"
            return
        fi
    done
    printf '%s\n' 'Noto Sans CJK font is required for ReliefMath tests' >&2
    return 1
}
