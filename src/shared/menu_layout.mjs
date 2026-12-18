/*
 * Shared menu layout helpers for title/list/footer screens.
 */

import { getMenuLabelScroller } from './text_scroll.mjs';
import { announceMenuItem, announceParameter } from './screen_reader.mjs';
import { truncateText } from './chain_ui_views.mjs';
/* LIST_LINE_HEIGHT owned by list_geometry.mjs (the leaf geometry module) —
 * imported and re-exported here so this file's existing importers keep
 * working without a second declaration to drift out of sync. */
import { LIST_LINE_HEIGHT } from './list_geometry.mjs';
export { LIST_LINE_HEIGHT };

/* Screen dimensions */
export const SCREEN_WIDTH = 128;
export const SCREEN_HEIGHT = 64;

/* Header and footer positioning */
export const TITLE_Y = 2;
export const TITLE_RULE_Y = 12;
export const FOOTER_TEXT_Y = SCREEN_HEIGHT - 7;
export const FOOTER_RULE_Y = FOOTER_TEXT_Y - 2;

/* List rendering */
export const LIST_TOP_Y = 15;
export const LIST_HIGHLIGHT_HEIGHT = LIST_LINE_HEIGHT;
export const LIST_HIGHLIGHT_OFFSET = 1;                 // Shift rect up 1px to vertically center
export const LIST_LABEL_X = 4;
export const LIST_VALUE_X = 92;
export const LIST_MAX_VISIBLE = 5;
export const LIST_INDICATOR_X = 120;
export const LIST_INDICATOR_BOTTOM_Y = SCREEN_HEIGHT - 2;
export const LIST_BOTTOM_WITH_FOOTER = FOOTER_RULE_Y - 1;

/* Text rendering */
export const DEFAULT_CHAR_WIDTH = 6;
export const FONT_HEIGHT = 7;        /* the host face's glyph height */
export const DEFAULT_LABEL_GAP = 6;
export const DEFAULT_VALUE_PADDING_RIGHT = 2;
export const VALUE_RIGHT_CLEARANCE = 10;  /* Clearance from scroll-arrow column (LIST_INDICATOR_X = 120) */
export const LIST_BOTTOM_CLEARANCE = FOOTER_RULE_Y - 2;  /* 2px clearance below footer rule for down-arrow */

/* Canonical footer-hint verb prefixes (cleanup step 9, U-2). The Move's jog
 * wheel click is "Click" (not "Push"); action words are lowercase. Build
 * hints with footerHint() so they don't drift back into verb soup:
 *   drawMenuFooter({ left: footerHint("click", "edit"), right: footerHint("jog", "scroll") })
 * Existing string-literal hints are equally valid as long as they follow the
 * same canon — pinned by tests/shadow/test_footer_verb_consistency.sh. */
export const FOOTER_VERBS = Object.freeze({
    click: "Click",   // jog-wheel click
    jog:   "Jog",     // jog-wheel turn
    back:  "Back",    // Back button
    hold:  "Hold",    // long-press
});

export function footerHint(verb, action) {
    const prefix = FOOTER_VERBS[verb] || verb;
    return action ? `${prefix}: ${action}` : `${prefix}: `;
}

/* Screen reader state - track last announced item to avoid redundant announcements */
let lastAnnouncedIndex = -1;
let lastAnnouncedLabel = "";

/*
 * THE DRAW SURFACE, injectable (as upstream's): drawMenuList, the arrows and
 * drawScrollbar take a `ctx` of { fillRect, print, setPixel?, textWidth? } and
 * default to this adapter over the device globals. The param-pages engine
 * already hands its ctx to drawMenuList (page_controller's menu page,
 * enum_list); before this the list ignored it and drew on the device, so a
 * module rendering the engine into a surface of its own got the header and
 * footer there and the list body on the screen.
 *
 * The globals are resolved at CALL time, so a probe that swaps them still
 * sees every draw, and with the default ctx every pixel is the one the
 * globals drew before.
 */
const DEVICE_CTX = {
    fillRect: (x, y, w, h, color) => fill_rect(x, y, w, h, color),
    print: (x, y, text, color) => print(x, y, text, color),
    setPixel: (x, y, color) => set_pixel(x, y, color),
    textWidth: (text) => (typeof text_width === 'function'
        ? text_width(String(text))
        : String(text).length * DEFAULT_CHAR_WIDTH),
};

/* A ctx from the param-page engine has no setPixel; a 1x1 fill is the same
 * pixel. */
function px(ctx, x, y, color) {
    if (ctx.setPixel) ctx.setPixel(x, y, color);
    else ctx.fillRect(x, y, 1, 1, color);
}

/* Filled-bar header (P7 restyle): white bar, BLACK text — the davebox
 * drawKitHeader treatment (UI_LANGUAGE §4), so host-native screens read as
 * the same app as the module's own chrome. The bar's bottom edge replaces
 * the old separate rule line (which sat at TITLE_RULE_Y = 12). */
/* `inverted` is accepted for Schwung's signature, where it fills the header
 * band (the "touched" look) instead of drawing it as text on black. This
 * fork's header IS the filled band at rest (the dAVEBOx kit header, above), so
 * an inverted header already looks the way it asks to, and the argument
 * changes nothing. */
// eslint-disable-next-line no-unused-vars
export function drawMenuHeader(title, titleRight = "", inverted = false) {
    fill_rect(0, 0, SCREEN_WIDTH, TITLE_RULE_Y - 1, 1);
    print(2, TITLE_Y, title, 0);

    if (titleRight) {
        const rightW = (typeof text_width === 'function') ? text_width(titleRight) : (titleRight.length * DEFAULT_CHAR_WIDTH);
        const rightX = SCREEN_WIDTH - rightW - 2;
        print(Math.max(2, rightX), TITLE_Y, titleRight, 0);
    }
}

/* A hint's KEY: the text before its colon ("Back: exit" -> "Back"), else its
 * first word. Schwung's footer decides where a hint sits from this. */
function hintKey(h) {
    const s = String(h).trim();
    const colon = s.indexOf(':');
    if (colon > 0) return s.slice(0, colon).trim();
    const sp = s.indexOf(' ');
    return sp > 0 ? s.slice(0, sp) : s;
}

/*
 * An ORDERED ARRAY of hint strings, Schwung's footer shape (upstream draws them
 * as [KEY] ACTION pills): the hints flow from the left in the order given, and
 * a BACK hint is pulled to the right edge with its room reserved first, so a
 * middle hint that does not fit is the one dropped, never Back. Here the pills
 * are this footer's text, so the array becomes the { left, right } pair below:
 * left = the flowing hints two spaces apart, right = the Back hint.
 */
function footerFromHints(hints) {
    const list = hints.map((h) => (h === undefined || h === null) ? "" : String(h).trim())
                      .filter(Boolean);
    const backIdx = list.findIndex((h) => /^back$/i.test(hintKey(h)));
    const right = backIdx >= 0 ? list[backIdx] : "";
    const flow = backIdx >= 0 ? list.filter((_, i) => i !== backIdx) : list;
    const measure = DEVICE_CTX.textWidth;
    const limit = SCREEN_WIDTH - 2 - (right ? measure(right) + DEFAULT_LABEL_GAP : 0);
    let left = "";
    for (const h of flow) {
        const next = left ? left + "  " + h : h;
        if (2 + measure(next) > limit) break;
        left = next;
    }
    return { left, right };
}

export function drawMenuFooter(text, y = FOOTER_TEXT_Y) {
    if (!text) return;
    if (Array.isArray(text)) {
        text = footerFromHints(text);
        if (!text.left && !text.right) return;
    }
    fill_rect(0, FOOTER_RULE_Y, SCREEN_WIDTH, 1, 1);
    if (typeof text === 'object' && (text.left !== undefined || text.right !== undefined)) {
        /* { left: "Back: exit", right: "Jog: browse" } */
        if (text.left) print(2, y, text.left, 1);
        if (text.right) {
            const rightW = (typeof text_width === 'function') ? text_width(text.right) : (text.right.length * DEFAULT_CHAR_WIDTH);
            print(SCREEN_WIDTH - rightW - 2, y, text.right, 1);
        }
    } else {
        print(2, y, text, 1);
    }
}

/* ---- Normative dialog buttons (UI_LANGUAGE §5) ----
 * ONE button implementation for every confirm dialog, host and module alike:
 * No left / Yes right; selected = filled box with black label; unselected =
 * outlined box with white label; Back = No, Jog = Yes. Geometry lifted from
 * the davebox dialog family (which had already been through one
 * consolidation) — its ui_dialogs.mjs now delegates here. */

/* A single button: filled when selected (black label), else outlined (white
 * label). The label is auto-centered at the 6px print font. */
export function drawDialogButton(x, y, w, h, sel, label) {
    /* MEASURE, never estimate: this font is proportional, so label.length *
     * DEFAULT_CHAR_WIDTH mis-centres every label that is not all average-width
     * glyphs (and is what let "Cancel" sit against its box edge). */
    const lw = (typeof text_width === 'function') ? text_width(label)
                                                  : label.length * DEFAULT_CHAR_WIDTH;
    const lx = x + Math.round((w - lw) / 2);
    /* Centre VERTICALLY too, from the glyph height: the fixed y+3 was right
     * for a 13px button and left the text against the bottom edge of an 11px
     * or 12px one. */
    const ly = y + Math.max(1, Math.round((h - FONT_HEIGHT) / 2));
    if (sel) {
        fill_rect(x, y, w, h, 1);
        print(lx, ly, label, 0);
    } else {
        drawRect(x, y, w, h, 1);
        print(lx, ly, label, 1);
    }
}

/* Canonical full-screen two-button row: No left, Yes right, bottom of screen.
 * `selYes` = the Yes button is the highlighted one. */
export function drawDialogYesNoRow(selYes, labels) {
    const l = labels || ["No", "Yes"];
    drawDialogButton(6, 46, 46, 13, !selYes, l[0]);
    drawDialogButton(74, 46, 46, 13, !!selYes, l[1]);
}

/* Single filled OK button (info dialogs), centered at a caller-set y. */
export function drawDialogOkButton(y) {
    drawDialogButton(49, y, 30, 12, true, "OK");
}

/* Shared two-option confirmation modal: header + optional quoted name + the
 * normative side-by-side button row. Used by the slot-preset (settings) and
 * master-preset (master_fx) overwrite/delete flows. selectedIndex indexes
 * `labels` ([No, Yes] — index 0 = No, the safe default the callers seed).
 * The button row expresses Back-cancels itself, so no footer is drawn; the
 * parameter is kept for call-site compatibility. */
export function drawConfirmModal({
    title,
    name,
    selectedIndex,
    labels = ["No", "Yes"],
    footer = "Back: cancel"   /* eslint-disable-line no-unused-vars */
}) {
    drawMenuHeader(title);
    if (name !== undefined && name !== null && name !== "") {
        print(LIST_LABEL_X, LIST_TOP_Y + 4, '"' + truncateText(String(name), 20) + '"', 1);
    }
    drawDialogYesNoRow(selectedIndex === 1, labels);
}

/* Shared "Save As" name preview (Schwung's drawNamePreview): header + quoted
 * name + an Edit / OK choice. Upstream calls it "the same widget as
 * drawConfirmModal, different labels", so here it is exactly that — this
 * fork's confirm modal, whose choice is the normative button row.
 * `selectedIndex` 0 = Edit, 1 = OK; the footer is accepted and, as on the
 * modal, expressed by the buttons rather than drawn. */
export function drawNamePreview({
    name,
    selectedIndex,
    title = "Save As",
    labels = ["Edit", "OK"],
    footer = "Back: cancel"   /* eslint-disable-line no-unused-vars */
}) {
    drawMenuHeader(title);
    print(LIST_LABEL_X, LIST_TOP_Y + 4, '"' + truncateText(String(name ?? ""), 20) + '"', 1);
    drawDialogYesNoRow(selectedIndex === 1, labels);
}

export function drawArrowUp(x, y, ctx = DEVICE_CTX) {
    px(ctx, x + 2, y, 1);
    px(ctx, x + 1, y + 1, 1);
    px(ctx, x + 3, y + 1, 1);
    for (let i = 0; i < 5; i++) {
        px(ctx, x + i, y + 2, 1);
    }
}

export function drawArrowDown(x, y, ctx = DEVICE_CTX) {
    for (let i = 0; i < 5; i++) {
        px(ctx, x + i, y, 1);
    }
    px(ctx, x + 1, y + 1, 1);
    px(ctx, x + 3, y + 1, 1);
    px(ctx, x + 2, y + 2, 1);
}

export function drawMenuList({
    /* The draw surface — see DEVICE_CTX. Every row, divider and arrow goes
     * through it. */
    ctx = DEVICE_CTX,
    items,
    selectedIndex,
    listArea,
    topY = LIST_TOP_Y,
    lineHeight = LIST_LINE_HEIGHT,
    highlightHeight = LIST_HIGHLIGHT_HEIGHT,
    highlightOffset = LIST_HIGHLIGHT_OFFSET,
    labelX = LIST_LABEL_X,
    valueX = LIST_VALUE_X,
    valueAlignRight = false,
    valuePaddingRight = DEFAULT_VALUE_PADDING_RIGHT,
    labelGap = DEFAULT_LABEL_GAP,
    maxVisible = 0,
    keepOffLastRow = true,
    indicatorX = LIST_INDICATOR_X,
    indicatorBottomY = LIST_INDICATOR_BOTTOM_Y,
    getLabel,
    getValue,
    getSubLabel = null,
    subLabelOffset = 9,
    editMode = false,
    scrollSelectedValue = false,
    prioritizeSelectedValue = false,
    selectedMinLabelChars = 6,
    announce = true  /* set false when the caller emits its own richer
                        screen-reader announcements (e.g. file-browser) to
                        avoid double-announcing each selection move */
}) {
    const totalItems = items.length;
    const itemHeight = getSubLabel ? (lineHeight + subLabelOffset) : lineHeight;
    const itemHighlightHeight = getSubLabel ? (lineHeight + subLabelOffset + 2) : highlightHeight;
    const resolvedTopY = listArea?.topY ?? topY;
    const resolvedBottomY = listArea?.bottomY ?? indicatorBottomY;
    /* THE HORIZONTAL EXTENT a row may paint: the selection highlight, the
     * divider rules and the right-aligned value run to it. The whole screen
     * unless the caller says otherwise, which is every caller but one -- the
     * param-pages lists, which a module can embed in a rect of its own and
     * which otherwise painted their highlight across the module's chrome. */
    const areaLeftX = listArea?.leftX ?? 0;
    const areaRightX = listArea?.rightX ?? SCREEN_WIDTH;
    const computedMaxVisible = maxVisible > 0
        ? maxVisible
        : Math.max(1, Math.floor((resolvedBottomY - resolvedTopY) / itemHeight));
    const effectiveMaxVisible = computedMaxVisible;
    let startIdx = 0;

    const maxSelectedRow = keepOffLastRow
        ? effectiveMaxVisible - 2
        : effectiveMaxVisible - 1;
    if (selectedIndex > maxSelectedRow) {
        startIdx = selectedIndex - maxSelectedRow;
    }
    let endIdx = Math.min(startIdx + effectiveMaxVisible, totalItems);

    /* Get label scroller for selected item and tick it */
    const labelScroller = getMenuLabelScroller();
    labelScroller.setSelected(selectedIndex);
    labelScroller.tick();  /* Auto-tick during draw */

    /* Announce selected item to screen reader if changed */
    if (announce && selectedIndex >= 0 && selectedIndex < totalItems && items[selectedIndex]?.type !== 'divider') {
        const selectedItem = items[selectedIndex];
        const selectedLabel = getLabel(selectedItem, selectedIndex);
        const selectedValue = getValue ? getValue(selectedItem, selectedIndex) : "";

        /* Only announce if index or label changed */
        if (selectedIndex !== lastAnnouncedIndex || selectedLabel !== lastAnnouncedLabel) {
            announceMenuItem(selectedLabel, selectedValue);
            lastAnnouncedIndex = selectedIndex;
            lastAnnouncedLabel = selectedLabel;
        }
    }

    for (let i = startIdx; i < endIdx; i++) {
        const y = resolvedTopY + (i - startIdx) * itemHeight;
        const item = items[i];
        const isSelected = i === selectedIndex;

        /* Divider: horizontal rule across the row with optional small caption */
        if (item && item.type === 'divider') {
            const midY = y + Math.floor(itemHeight / 2);
            if (item.label) {
                const captionW = item.label.length * DEFAULT_CHAR_WIDTH;
                const captionX = labelX;
                /* Line left of caption */
                ctx.fillRect(areaLeftX, midY, captionX - 2 - areaLeftX, 1, 1);
                ctx.print(captionX, midY - 3, item.label, 1);
                /* Line right of caption */
                const rightStart = captionX + captionW + 2;
                ctx.fillRect(rightStart, midY, Math.max(0, areaRightX - rightStart), 1, 1);
            } else {
                ctx.fillRect(areaLeftX + 2, midY, areaRightX - areaLeftX - 4, 1, 1);
            }
            continue;
        }

        const labelPrefix = isSelected ? "> " : "  ";
        let label = getLabel(item, i);
        const fullLabel = label; /* Keep original for scrolling */
        const valueRaw = getValue ? getValue(item, i) : "";
        const fullValue = valueRaw ? String(valueRaw) : "";
        let displayValue = fullValue;
        let resolvedValueX = valueX;
        let maxLabelChars = 0;

        if (valueAlignRight && fullValue) {
            let valueXFloor = valueX;
            /* ⚠ NOT gated on isSelected. A caller whose valueX floor equals
             * labelX (drawPageChromeList: "the floor goes to the list's own
             * left edge") relies on THIS reservation to give the label any
             * room at all — and an inert list draws every row unselected
             * (selectedIndex === -1), so gating on isSelected left every row
             * but the selected one with a zero-width label budget. A long
             * value then right-aligned all the way back to valueXFloor ===
             * labelX, maxLabelWidth went negative, the `> 0` guard below left
             * the label UNtruncated, and both strings printed at the same x —
             * the "PKBsBia Synth FN" overlap on the module editor's My
             * Presets page (Preset row, unselected: cursor was on Delete). */
            if (prioritizeSelectedValue) {
                const minLabelChars = Math.max(0, selectedMinLabelChars | 0);
                const minLabelWidth = ((labelPrefix.length + minLabelChars) * DEFAULT_CHAR_WIDTH) + labelGap;
                valueXFloor = labelX + minLabelWidth;
            }

            resolvedValueX = areaRightX - (fullValue.length * DEFAULT_CHAR_WIDTH) - valuePaddingRight;
            if (resolvedValueX < valueXFloor) {
                resolvedValueX = valueXFloor;
            }

            const maxValueWidth = Math.max(0, areaRightX - valuePaddingRight - resolvedValueX);
            const maxValueChars = Math.floor(maxValueWidth / DEFAULT_CHAR_WIDTH);
            if (maxValueChars > 0 && fullValue.length > maxValueChars) {
                if (isSelected && scrollSelectedValue) {
                    displayValue = labelScroller.getScrolledText(fullValue, maxValueChars);
                } else {
                    displayValue = truncateText(fullValue, maxValueChars);
                }
            }

            const maxLabelWidth = Math.max(0, resolvedValueX - labelX - labelGap);
            maxLabelChars = Math.floor((maxLabelWidth - (labelPrefix.length * DEFAULT_CHAR_WIDTH)) / DEFAULT_CHAR_WIDTH);
        } else {
            /* No value, label can use full width minus prefix and indicator */
            const maxLabelWidth = indicatorX - labelX - labelGap;
            maxLabelChars = Math.floor((maxLabelWidth - (labelPrefix.length * DEFAULT_CHAR_WIDTH)) / DEFAULT_CHAR_WIDTH);
        }

        if (maxLabelChars > 0) {
            if (isSelected && fullLabel.length > maxLabelChars) {
                /* Selected item with long text: use scroller */
                label = labelScroller.getScrolledText(fullLabel, maxLabelChars);
            } else {
                /* Truncate non-selected or short text */
                label = truncateText(fullLabel, maxLabelChars);
            }
        }

        if (isSelected) {
            ctx.fillRect(areaLeftX, y - highlightOffset, areaRightX - areaLeftX, itemHighlightHeight, 1);
            ctx.print(labelX, y, `${labelPrefix}${label}`, 0);
            if (displayValue) {
                /* Show brackets around value when in edit mode */
                const shownValue = editMode ? `[${displayValue}]` : displayValue;
                /* When valueAlignRight and editMode, shift left to account for added brackets */
                const editValueX = (editMode && valueAlignRight)
                    ? resolvedValueX - (1 * DEFAULT_CHAR_WIDTH)  /* Shift left for right bracket */
                    : resolvedValueX;
                ctx.print(editValueX, y, shownValue, 0);
            }
        } else {
            ctx.print(labelX, y, `${labelPrefix}${label}`, 1);
            if (displayValue) {
                ctx.print(resolvedValueX, y, displayValue, 1);
            }
        }

        if (getSubLabel) {
            const subLabel = getSubLabel(item, i);
            if (subLabel) {
                const subY = y + subLabelOffset;
                const subX = labelX + (2 * DEFAULT_CHAR_WIDTH);
                ctx.print(subX, subY, subLabel, isSelected ? 0 : 1);
            }
        }
    }

    if (startIdx > 0) {
        drawArrowUp(indicatorX, resolvedTopY, ctx);
    }
    if (endIdx < totalItems) {
        drawArrowDown(indicatorX, resolvedBottomY - 2, ctx);
    }
}

/*
 * THE ONE SCROLLBAR (Schwung's, exported for a module's own scrolling surface).
 *
 * ⚠ FORK: this fork's own lists (drawMenuList) and drawScrollableText still
 * draw the up/down arrows, the dAVEBOx UI language; nothing in the fork calls
 * this. It is here so a module written for Schwung that imports it draws the
 * bar it was written against instead of failing to link.
 * A SCROLLBAR, NOT ARROWS — it says everything they said and
 * two things more, in a narrower column.
 *
 * The arrows report only "there is more, that way". The bar reports that, plus
 * HOW MUCH more and WHERE you are in it, which is the question a 47-model list
 * actually raises. Keeping both would be drawing the same fact twice.
 *
 * It is also cheaper in the only currency this screen has. The arrows are 5px
 * wide at indicatorX and force a 10px per-row clearance on the two rows they
 * touch, so a value on those rows is truncated to make room for a glyph beside
 * it. The bar owns ONE column at the far edge and overlaps no row, so that
 * reservation goes away entirely.
 *
 * THE THUMB HAS A 2px FLOOR. At 47 items in 5 rows its true height is 1.4px and
 * a 1px thumb is indistinguishable from a tick of the track: it would report
 * position and lose extent, which is half of what a bar is for.
 *
 * EXPORTED, because a list is not the only thing that scrolls. This lived
 * inline in drawMenuList and `scrollable_text.mjs` went on drawing the arrows
 * it replaced — so the help viewer's topic LIST wore a bar and the help TEXT
 * one row further in wore arrows, in the same session, on the same jog. One
 * screen cannot be told it is two different products. Any new scrolling
 * surface calls this; nothing draws its own.
 *
 * @param {number} topY        first row's y (the track starts here)
 * @param {number} bottomY     hard floor — the track never runs past it
 * @param {number} rowHeight   pitch between rows
 * @param {number} rowInk      ink height of ONE row (glyphs, not the pitch)
 * @param {number} windowRows  how many rows the window holds
 * @param {number} total       total rows
 * @param {number} startIdx    index of the first visible row
 * @param {number} [visible]   how many are drawn right now (defaults to the window)
 */
export function drawScrollbar({
    ctx = DEVICE_CTX,
    topY,
    bottomY,
    rowHeight,
    rowInk,
    windowRows,
    total,
    startIdx,
    visible = windowRows,
    /* The right edge of the surface the bar belongs to -- the screen, unless
     * the list was drawn into a caller's rect. */
    rightX = SCREEN_WIDTH,
}) {
    /* Nothing to scroll: no bar, and the row budget it would have cost is
     * given back. */
    if (!(startIdx > 0 || startIdx + visible < total)) return;

    const trackX = rightX - 2;
    /*
     * THE TRACK COVERS THE ROWS, NOT THE RECT.
     *
     * Run to bottomY and it overhangs: the rect is 10..54 but the last row's
     * glyphs end at 52, so the final dot sat two rows below anything it was
     * measuring, flush at the top and adrift at the bottom. Reported from a
     * whole-screen render — and only visible there, which is why the earlier
     * crop missed it.
     *
     * Measured on the WINDOW, not on the rows currently visible. At the end of
     * a list keepOffLastRow draws one row fewer, and a track that shortened as
     * you reached the bottom would read as the list itself shrinking.
     */
    const trackBottom = Math.min(bottomY, topY + (windowRows - 1) * rowHeight + rowInk);
    const trackH = trackBottom - topY;
    if (trackH <= 0) return;
    /* Dotted, so the track reads as the extent of the list and the thumb as a
     * solid object on it. A solid track would make a second rule down the edge
     * of every scrolling screen. */
    for (let y = topY; y < trackBottom; y += 2) px(ctx, trackX, y, 1);
    const thumbH = Math.max(2, Math.round((visible / total) * trackH));
    const maxStart = total - visible;
    const ty = topY + (maxStart > 0
        ? Math.round((startIdx / maxStart) * (trackH - thumbH)) : 0);
    ctx.fillRect(trackX, ty, 1, thumbH, 1);
}

export const menuLayoutDefaults = {
    footerY: FOOTER_TEXT_Y,
    listTopY: LIST_TOP_Y,
    listBottomWithFooter: LIST_BOTTOM_WITH_FOOTER,
    listBottomNoFooter: LIST_INDICATOR_BOTTOM_Y
};


/* === Parameter Overlay === */
/* A centered overlay for showing parameter name and value feedback */

const OVERLAY_DURATION_TICKS = 240;  /* ~4 seconds at 60fps, dismissed on UI interaction */
const OVERLAY_WIDTH = 120;
const OVERLAY_HEIGHT = 28;

let overlayActive = false;
let overlayName = "";
let overlayValue = "";
let overlayTimeout = 0;

/**
 * Show the parameter overlay with a name and value
 * @param {string} name - Parameter name to display
 * @param {string} value - Value to display (e.g., "50%" or "3")
 * @param {number} [durationTicks] - Optional custom duration in ticks
 */
export function showOverlay(name, value, durationTicks) {
    const sameContent = overlayActive && overlayName === name && overlayValue === value;
    overlayActive = true;
    overlayName = name;
    overlayValue = value;
    overlayTimeout = durationTicks || OVERLAY_DURATION_TICKS;
    /* Announce only when content changes to avoid per-frame D-Bus spam. */
    if (!sameContent) {
        announceParameter(name, value);
    }
}

/**
 * Hide the overlay immediately
 */
export function hideOverlay() {
    overlayActive = false;
    overlayTimeout = 0;
}

/**
 * Check if a MIDI message should dismiss the overlay, and dismiss if so.
 * Call this at the start of onMidiMessage handlers.
 * @param {Uint8Array} msg - MIDI message
 * @returns {boolean} true if overlay was dismissed (caller should return early to consume input)
 */
export function dismissOverlayOnInput(msg) {
    if (!overlayActive || !msg || msg.length < 3) return false;

    const status = msg[0] & 0xF0;
    const data1 = msg[1];
    const data2 = msg[2];

    /* Dismiss on button press (CC with value > 63), note on, or knob turn */
    const isButtonPress = (status === 0xB0 && data2 > 63);
    const isNoteOn = (status === 0x90 && data2 > 0);
    const isKnobTurn = (status === 0xB0 && data1 >= 71 && data1 <= 79);

    if (isButtonPress || isNoteOn || isKnobTurn) {
        hideOverlay();
        return true;
    }
    return false;
}

/**
 * Check if overlay is currently active
 * @returns {boolean}
 */
export function isOverlayActive() {
    return overlayActive;
}

/**
 * Tick the overlay timer - call this in your tick() function
 * @returns {boolean} true if overlay state changed (needs redraw)
 */
export function tickOverlay() {
    if (overlayTimeout > 0) {
        overlayTimeout--;
        if (overlayTimeout === 0) {
            overlayActive = false;
            return true;  /* State changed, needs redraw */
        }
    }
    return false;
}

/**
 * Draw the overlay if active - call this at the end of your draw function
 */
export function drawOverlay() {
    if (!overlayActive || !overlayName) return;

    const boxX = (SCREEN_WIDTH - OVERLAY_WIDTH) / 2;
    const boxY = (SCREEN_HEIGHT - OVERLAY_HEIGHT) / 2;

    /* Background and border */
    fill_rect(boxX, boxY, OVERLAY_WIDTH, OVERLAY_HEIGHT, 0);  /* Clear background */
    fill_rect(boxX, boxY, OVERLAY_WIDTH, 1, 1);     /* Top border */
    fill_rect(boxX, boxY + OVERLAY_HEIGHT - 1, OVERLAY_WIDTH, 1, 1);  /* Bottom border */
    fill_rect(boxX, boxY, 1, OVERLAY_HEIGHT, 1);     /* Left border */
    fill_rect(boxX + OVERLAY_WIDTH - 1, boxY, 1, OVERLAY_HEIGHT, 1);  /* Right border */

    /* Parameter name and value */
    const displayName = overlayName.length > 18 ? overlayName.substring(0, 18) : overlayName;
    print(boxX + 4, boxY + 2, displayName, 1);
    print(boxX + 4, boxY + 14, `Value: ${overlayValue}`, 1);
}

/* === Status Overlay === */
/* A centered overlay for status/loading messages */

const STATUS_OVERLAY_WIDTH = 120;
const STATUS_OVERLAY_HEIGHT = 40;

/* Helper to draw rectangle outline using fill_rect */
export function drawRect(x, y, w, h, color) {
    fill_rect(x, y, w, 1, color);           /* Top */
    fill_rect(x, y + h - 1, w, 1, color);   /* Bottom */
    fill_rect(x, y, 1, h, color);           /* Left */
    fill_rect(x + w - 1, y, 1, h, color);   /* Right */
}

/**
 * Draw a centered status overlay with title and message
 * Used for loading states, installation progress, etc.
 * @param {string} title - Title text (e.g., "Installing")
 * @param {string} message - Message text (e.g., "Mini-JV v0.2.0")
 */
export function drawStatusOverlay(title, message) {
    const boxX = (SCREEN_WIDTH - STATUS_OVERLAY_WIDTH) / 2;
    const boxY = (SCREEN_HEIGHT - STATUS_OVERLAY_HEIGHT) / 2;

    /* Background and double border */
    fill_rect(boxX, boxY, STATUS_OVERLAY_WIDTH, STATUS_OVERLAY_HEIGHT, 0);
    drawRect(boxX, boxY, STATUS_OVERLAY_WIDTH, STATUS_OVERLAY_HEIGHT, 1);
    drawRect(boxX + 1, boxY + 1, STATUS_OVERLAY_WIDTH - 2, STATUS_OVERLAY_HEIGHT - 2, 1);

    /* Center title */
    const titleW = title.length * 6;
    print(Math.floor((SCREEN_WIDTH - titleW) / 2), boxY + 10, title, 1);

    /* Center message */
    const msgW = message.length * 6;
    print(Math.floor((SCREEN_WIDTH - msgW) / 2), boxY + 24, message, 1);
}

/**
 * Draw a post-install or error message overlay with multiple lines
 * @param {string} title - Title (e.g., "Install Complete" or "Load Error")
 * @param {string[]} messageLines - Pre-wrapped message lines
 * @param {boolean} showOk - Whether to show [OK] button (default: true)
 */
export function drawMessageOverlay(title, messageLines, showOk = true) {
    const lineCount = Math.min(messageLines ? messageLines.length : 0, 4);
    const boxHeight = showOk ? (36 + lineCount * 10) : (24 + lineCount * 10);
    const boxX = (SCREEN_WIDTH - STATUS_OVERLAY_WIDTH) / 2;
    const boxY = (SCREEN_HEIGHT - boxHeight) / 2;

    /* Background and double border */
    fill_rect(boxX, boxY, STATUS_OVERLAY_WIDTH, boxHeight, 0);
    drawRect(boxX, boxY, STATUS_OVERLAY_WIDTH, boxHeight, 1);
    drawRect(boxX + 1, boxY + 1, STATUS_OVERLAY_WIDTH - 2, boxHeight - 2, 1);

    /* Center title */
    const titleW = title.length * 6;
    print(Math.floor((SCREEN_WIDTH - titleW) / 2), boxY + 6, title, 1);

    /* Message lines */
    if (messageLines) {
        for (let i = 0; i < lineCount; i++) {
            const line = messageLines[i];
            const lineW = line.length * 6;
            print(Math.floor((SCREEN_WIDTH - lineW) / 2), boxY + 18 + i * 10, line, 1);
        }
    }

    /* OK button — the shared dialog button, always the highlighted action */
    if (showOk) {
        drawDialogOkButton(boxY + boxHeight - 16);
    }
}

/**
 * Draw a Yes/No confirm overlay. Caller manages the active state and reads
 * input (Back = No, Jog = Yes — there is no browsable selection here, so the
 * Yes button renders highlighted as the jog-commit default action).
 * @param {string} title - Title (e.g., "Speaker Feedback Risk")
 * @param {string[]} messageLines - Pre-wrapped message lines. Caller should
 *   wrap to ≤ 20 chars per line; lines beyond the first 5 are dropped.
 */
export function drawConfirmOverlay(title, messageLines, footer) {
    /* 8px body line spacing (vs 10 in drawMessageOverlay) lets a 5-line
     * confirm message fit the 64 px display without clipping the title. */
    const lineCount = Math.min(messageLines ? messageLines.length : 0, 5);
    const boxHeight = 36 + lineCount * 8;
    const boxX = (SCREEN_WIDTH - STATUS_OVERLAY_WIDTH) / 2;
    const boxY = (SCREEN_HEIGHT - boxHeight) / 2;

    fill_rect(boxX, boxY, STATUS_OVERLAY_WIDTH, boxHeight, 0);
    drawRect(boxX, boxY, STATUS_OVERLAY_WIDTH, boxHeight, 1);
    drawRect(boxX + 1, boxY + 1, STATUS_OVERLAY_WIDTH - 2, boxHeight - 2, 1);

    const titleW = title.length * 6;
    print(Math.floor((SCREEN_WIDTH - titleW) / 2), boxY + 6, title, 1);

    if (messageLines) {
        for (let i = 0; i < lineCount; i++) {
            const line = messageLines[i];
            const lineW = line.length * 6;
            print(Math.floor((SCREEN_WIDTH - lineW) / 2), boxY + 18 + i * 8, line, 1);
        }
    }

    /* Normative button row inside the box (replaces the old text footer). A
     * caller-supplied footer string still wins for bespoke key mappings. */
    if (footer) {
        const footerW = footer.length * 6;
        print(Math.floor((SCREEN_WIDTH - footerW) / 2), boxY + boxHeight - 12, footer, 1);
    } else {
        const by = boxY + boxHeight - 15;
        drawDialogButton(boxX + 10, by, 44, 12, false, 'No');
        drawDialogButton(boxX + STATUS_OVERLAY_WIDTH - 10 - 44, by, 44, 12, true, 'Yes');
    }
}

/* Note: Label scroller is auto-ticked inside drawMenuList() */

/* ── THE LOADING SCREEN ────────────────────────────────────────────────────
 * One layout for every "something is loading" moment, so a load that passes
 * through more than one of them does not look like three different products:
 * the header bar says LOADING, the NAME of what is loading is the one big
 * thing on the panel, and a small line under it names the stage.
 *
 * `name` may be empty (nothing is named yet); `stage` may be empty (nothing
 * useful to add). Both are centred by MEASURED width — the callers this
 * replaced centred by `text.length * 5`, which is not this font's advance and
 * left every line a few pixels off-centre. */
export function drawLoadingScreen(name, stage) {
    clear_screen();
    drawMenuHeader("LOADING");
    const centre = (text, y) => {
        const t = String(text);
        const w = (typeof text_width === 'function') ? text_width(t) : t.length * DEFAULT_CHAR_WIDTH;
        print(Math.max(0, Math.floor((SCREEN_WIDTH - w) / 2)), y, t, 1);
    };
    const clip = (t, n) => (t.length > n ? t.slice(0, n - 1) + "\u2026" : t);
    if (name)  centre(clip(String(name), 21), 26);
    if (stage) centre(String(stage), 44);
}

/* A ROW of buttons sized to their labels. Fixed widths are how a label ends up
 * touching its border: "Cancel" needs 15px more than "1x" and a row that gives
 * them the same box either clips the long one or wastes the short one. Each
 * button gets its measured label plus `pad` either side, the leftover is
 * shared out evenly, and the row spans `x0`..`x1`.
 *
 * `buttons` = [{ label, sel }] in draw order. */
export function drawDialogButtonRow(y, h, buttons, opts) {
    const o = opts || {};
    const pad = o.pad == null ? 6 : o.pad, gap = o.gap == null ? 4 : o.gap;
    const x0 = o.x0 == null ? 4 : o.x0, x1 = o.x1 == null ? SCREEN_WIDTH - 4 : o.x1;
    const n = buttons.length;
    if (!n) return;
    const meas = (t) => ((typeof text_width === 'function') ? text_width(String(t))
                                                            : String(t).length * DEFAULT_CHAR_WIDTH);
    const widths = buttons.map((b) => meas(b.label) + pad * 2);
    const span = x1 - x0 - gap * (n - 1);
    let used = widths.reduce((a, b) => a + b, 0);
    if (used < span) {
        const extra = Math.floor((span - used) / n);
        for (let i = 0; i < n; i++) widths[i] += extra;
        used = widths.reduce((a, b) => a + b, 0);
    }
    /* Over budget: take it off the widest first, so a short label never loses
     * the padding it needs while a long one keeps slack. */
    while (used > span) {
        let wi = 0;
        for (let i = 1; i < n; i++) if (widths[i] > widths[wi]) wi = i;
        widths[wi]--; used--;
    }
    let x = x0;
    for (let i = 0; i < n; i++) {
        drawDialogButton(x, y, widths[i], h, !!buttons[i].sel, String(buttons[i].label));
        x += widths[i] + gap;
    }
}
