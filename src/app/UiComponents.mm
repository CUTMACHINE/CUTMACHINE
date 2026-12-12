#import "UiComponents.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "CaptionGeneration.h"
#include "NumberScrub.h"
#include "UiTheme.h"
#include "UiThemeAppKit.h"

namespace {

CGFloat CGF(double value) { return static_cast<CGFloat>(value); }

}  // namespace

@interface CMIndustrialButton : NSButton
@end

// IE7 -- docs/roadmap/INSPECTEUR-2026-11.md. A click turns an NSButton's
// state, whatever its type: AppKit's cell calls -setNextState at the end of
// every click, a push button's included (measured on 25 November 2026 with
// performClick: and a default button). CMIndustrialButton draws an « on »
// state as active -- the accent edge, the lighter plate -- so a push button
// stayed lit after one click until the next: the × of an effect's section,
// « INSÉRER », « ÉCRASER », a wheel's reset, all seen on the captures of the
// screen pass. A push button keeps the state its owner sets (SOURCE ON sets
// its own); only a toggle (CMMakeStyledToggle) turns with a click.
@interface CMIndustrialButtonCell : NSButtonCell
@end

@implementation CMIndustrialButtonCell {
    BOOL _toggles;
}

- (void)setButtonType:(NSButtonType)type {
    [super setButtonType:type];
    _toggles = type == NSButtonTypePushOnPushOff ||
               type == NSButtonTypeToggle || type == NSButtonTypeOnOff ||
               type == NSButtonTypeSwitch || type == NSButtonTypeRadio;
}

- (void)setNextState {
    if (_toggles) [super setNextState];
}

@end

@implementation CMIndustrialButton {
    NSTrackingArea* _trackingArea;
    BOOL _hovered;
    CALayer* _hoverEdge;
    CALayer* _activeEdge;
}

- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.bordered = NO;
        self.wantsLayer = YES;
        self.focusRingType = NSFocusRingTypeExterior;
        _hoverEdge = [CALayer layer];
        _activeEdge = [CALayer layer];
        [self.layer addSublayer:_hoverEdge];
        [self.layer addSublayer:_activeEdge];
    }
    return self;
}

+ (Class)cellClass {
    return [CMIndustrialButtonCell class];
}

- (BOOL)wantsUpdateLayer {
    return YES;
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackingArea) [self removeTrackingArea:_trackingArea];
    _trackingArea = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:NSTrackingInVisibleRect | NSTrackingMouseEnteredAndExited |
                     NSTrackingActiveInActiveApp
               owner:self
            userInfo:nil];
    [self addTrackingArea:_trackingArea];
}

- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    _hovered = YES;
    self.needsDisplay = YES;
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    _hovered = NO;
    self.needsDisplay = YES;
}

- (void)setEnabled:(BOOL)enabled {
    [super setEnabled:enabled];
    self.needsDisplay = YES;
}

- (void)setState:(NSControlStateValue)state {
    [super setState:state];
    self.needsDisplay = YES;
}

- (void)setTitle:(NSString*)title {
    [super setTitle:title];
    self.needsDisplay = YES;
}

- (void)updateLayer {
    const BOOL pressed = self.highlighted;
    const BOOL active = self.state == NSControlStateValueOn;
    ui::theme::Color background = ui::theme::kSurfaceControl;
    if (!self.enabled)
        background = ui::theme::kSurfacePanel;
    else if (pressed)
        background = ui::theme::Mix(ui::theme::kSurfaceControl,
                                    ui::theme::kSurfaceBase, 0.20f);
    else if (_hovered || active)
        background = ui::theme::kSurfaceControlHi;
    self.layer.backgroundColor = CMThemeColor(background).CGColor;
    self.layer.cornerRadius = 0.0;

    const ui::theme::Color textColor =
        self.enabled
            ? (active ? ui::theme::kTextPrimary : ui::theme::kTextSecondary)
            : ui::theme::kTextTertiary;
    NSMutableParagraphStyle* style = [[NSMutableParagraphStyle alloc] init];
    style.alignment = NSTextAlignmentCenter;
    self.attributedTitle = [[NSAttributedString alloc]
        initWithString:self.title ?: @""
            attributes:@{
                NSForegroundColorAttributeName : CMThemeColor(textColor),
                NSFontAttributeName :
                    CMFont(ui::theme::kFontSizeSmall, NSFontWeightSemibold),
                NSParagraphStyleAttributeName : style,
            }];

    _hoverEdge.frame = CGRectMake(0.0, self.bounds.size.height - 2.0,
                                  self.bounds.size.width, 2.0);
    _hoverEdge.backgroundColor = CMThemeColor(ui::theme::kTextPrimary).CGColor;
    _hoverEdge.hidden = !_hovered || pressed || !self.enabled;
    _activeEdge.frame = CGRectMake(0.0, 0.0, self.bounds.size.width, 2.0);
    _activeEdge.backgroundColor = CMThemeColor(ui::theme::kAccent).CGColor;
    _activeEdge.hidden = !active || !self.enabled;
}

@end

@interface CMPanelChromeView ()
- (void)layoutChromeForSize:(NSSize)size;
@end

@implementation CMPanelChromeView {
    NSView* _headerView;
    NSTextField* _titleLabel;
    NSView* _contentView;
}

- (instancetype)initWithFrame:(NSRect)frame title:(NSString*)title {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layer.backgroundColor = CMSurfacePanelColor().CGColor;

        _headerView = [[NSView alloc] initWithFrame:NSZeroRect];
        _headerView.wantsLayer = YES;
        _headerView.layer.backgroundColor = CMSurfaceRaisedColor().CGColor;
        [self addSubview:_headerView];

        NSView* headerBorder = [[NSView alloc] initWithFrame:NSZeroRect];
        headerBorder.wantsLayer = YES;
        headerBorder.layer.backgroundColor = CMBorderSubtleColor().CGColor;
        headerBorder.identifier = @"CMPanelChromeHeaderBorder";
        [_headerView addSubview:headerBorder];

        _titleLabel = [NSTextField labelWithString:title ?: @""];
        _titleLabel.font =
            CMFont(ui::theme::kFontSizeSection, NSFontWeightSemibold);
        _titleLabel.textColor = CMTextSecondaryColor();
        _titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        [_headerView addSubview:_titleLabel];

        _contentView = [[NSView alloc] initWithFrame:NSZeroRect];
        [self addSubview:_contentView];

        [self layoutChromeForSize:frame.size];
    }
    return self;
}

- (void)layoutChromeForSize:(NSSize)size {
    const CGFloat headerHeight = CGF(ui::theme::kPanelHeaderHeight);
    const CGFloat inset = CGF(ui::theme::kSpaceM);
    _headerView.frame =
        NSMakeRect(0.0, size.height - headerHeight, size.width, headerHeight);
    for (NSView* subview in _headerView.subviews) {
        if ([subview.identifier isEqualToString:@"CMPanelChromeHeaderBorder"])
            subview.frame = NSMakeRect(0.0, 0.0, size.width, 1.0);
    }
    _titleLabel.frame =
        NSMakeRect(inset, 0.0, std::max<CGFloat>(0.0, size.width - 2 * inset),
                   headerHeight);
    _contentView.frame =
        NSMakeRect(0.0, 0.0, size.width,
                   std::max<CGFloat>(0.0, size.height - headerHeight));
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    [self layoutChromeForSize:newSize];
}

- (NSString*)title {
    return _titleLabel.stringValue;
}

- (void)setTitle:(NSString*)title {
    _titleLabel.stringValue = title ?: @"";
}

- (NSView*)contentView {
    return _contentView;
}

@end

@interface CMControlRowView ()
- (void)layoutRowForSize:(NSSize)size;
@end

@implementation CMControlRowView {
    NSTextField* _label;
    NSTextField* _valueLabel;
    NSView* _controlContainer;
}

- (instancetype)initWithFrame:(NSRect)frame labelText:(NSString*)labelText {
    if ((self = [super initWithFrame:frame])) {
        _label = [NSTextField labelWithString:labelText ?: @""];
        _label.font = CMFont(ui::theme::kFontSizeBody, NSFontWeightRegular);
        _label.textColor = CMTextPrimaryColor();
        _label.lineBreakMode = NSLineBreakByTruncatingTail;
        [self addSubview:_label];

        _valueLabel = [NSTextField labelWithString:@""];
        _valueLabel.font = [NSFont
            monospacedDigitSystemFontOfSize:CGF(ui::theme::kFontSizeBody)
                                     weight:NSFontWeightRegular];
        _valueLabel.textColor = CMTextSecondaryColor();
        _valueLabel.alignment = NSTextAlignmentRight;
        [self addSubview:_valueLabel];

        _controlContainer = [[NSView alloc] initWithFrame:NSZeroRect];
        [self addSubview:_controlContainer];

        [self layoutRowForSize:frame.size];
    }
    return self;
}

- (void)layoutRowForSize:(NSSize)size {
    // label | value | control, left to right -- see UiComponents.h.
    constexpr CGFloat kLabelWidth = 108.0;
    constexpr CGFloat kValueWidth = 56.0;
    const CGFloat inset = CGF(ui::theme::kSpaceM);
    const CGFloat gap = CGF(ui::theme::kSpaceS);
    _label.frame = NSMakeRect(inset, 0.0, kLabelWidth, size.height);
    _valueLabel.frame =
        NSMakeRect(inset + kLabelWidth, 0.0, kValueWidth, size.height);
    const CGFloat controlX = inset + kLabelWidth + kValueWidth + gap;
    _controlContainer.frame = NSMakeRect(
        controlX, 0.0, std::max<CGFloat>(0.0, size.width - controlX - inset),
        size.height);
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    [self layoutRowForSize:newSize];
}

- (NSTextField*)label {
    return _label;
}

- (NSTextField*)valueLabel {
    return _valueLabel;
}

- (NSView*)controlContainer {
    return _controlContainer;
}

@end

NSTextField* CMMakeSectionHeader(NSString* title) {
    NSString* caption =
        [NSString stringWithFormat:@"— %@", title.uppercaseString ?: @""];
    NSTextField* header = [NSTextField labelWithString:caption];
    header.font = CMFont(ui::theme::kFontSizeCaption, NSFontWeightSemibold);
    header.textColor = CMThemeColor(ui::theme::kTextTertiary);
    NSMutableAttributedString* attributed = [[NSMutableAttributedString alloc]
        initWithString:caption
            attributes:@{
                NSForegroundColorAttributeName :
                    CMThemeColor(ui::theme::kTextTertiary),
                NSFontAttributeName :
                    CMFont(ui::theme::kFontSizeCaption, NSFontWeightSemibold),
            }];
    [attributed
        addAttributes:@{
            NSForegroundColorAttributeName : CMThemeColor(ui::theme::kAccent),
            NSFontAttributeName :
                CMFont(ui::theme::kFontSizeCaption, NSFontWeightBold),
        }
                range:NSMakeRange(0, std::min<NSUInteger>(1, caption.length))];
    header.attributedStringValue = attributed;
    return header;
}

NSButton* CMMakeStyledButton(NSString* title, id target, SEL action) {
    CMIndustrialButton* button =
        [[CMIndustrialButton alloc] initWithFrame:NSZeroRect];
    button.title = title ?: @"";
    button.target = target;
    button.action = action;
    button.font = CMFont(ui::theme::kFontSizeSmall, NSFontWeightMedium);
    return button;
}

NSButton* CMMakeStyledToggle(NSString* title, id target, SEL action) {
    NSButton* toggle = CMMakeStyledButton(title, target, action);
    [toggle setButtonType:NSButtonTypePushOnPushOff];
    return toggle;
}

NSSlider* CMMakeStyledSlider(double minValue, double maxValue, id target,
                             SEL action) {
    NSSlider* slider = [[NSSlider alloc] initWithFrame:NSZeroRect];
    slider.minValue = minValue;
    slider.maxValue = maxValue;
    slider.target = target;
    slider.action = action;
    slider.controlSize = NSControlSizeSmall;
    slider.trackFillColor = CMThemeColor(ui::theme::kAccent);
    return slider;
}

@interface CMTabStripView ()
- (void)cmLayoutStripForSize:(NSSize)size;
- (void)cmUpdateHighlighting;
- (void)cmButtonPressed:(NSButton*)sender;
@end

@implementation CMTabStripView {
    NSMutableArray<NSButton*>* _buttons;
}

- (instancetype)initWithFrame:(NSRect)frame titles:(NSArray<NSString*>*)titles {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layer.backgroundColor = CMSurfaceRaisedColor().CGColor;

        _buttons = [NSMutableArray array];
        for (NSString* title in titles) {
            NSButton* button =
                [NSButton buttonWithTitle:title ?: @""
                                   target:self
                                   action:@selector(cmButtonPressed:)];
            button.bordered = NO;
            button.tag = static_cast<NSInteger>(_buttons.count);
            [self addSubview:button];
            [_buttons addObject:button];
        }
        _selectedIndex = 0;
        [self cmLayoutStripForSize:frame.size];
        [self cmUpdateHighlighting];
    }
    return self;
}

- (void)cmLayoutStripForSize:(NSSize)size {
    const CGFloat tabWidth =
        _buttons.count == 0 ? 0.0
                            : size.width / static_cast<CGFloat>(_buttons.count);
    for (NSUInteger index = 0; index < _buttons.count; ++index) {
        _buttons[index].frame = NSMakeRect(
            static_cast<CGFloat>(index) * tabWidth, 0.0, tabWidth, size.height);
    }
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    [self cmLayoutStripForSize:newSize];
}

- (void)cmUpdateHighlighting {
    for (NSUInteger index = 0; index < _buttons.count; ++index) {
        NSButton* button = _buttons[index];
        const BOOL active = static_cast<NSInteger>(index) == _selectedIndex;
        button.wantsLayer = YES;
        button.layer.backgroundColor =
            CMThemeColor(active ? ui::theme::kSurfaceControlHi
                                : ui::theme::kSurfaceControl)
                .CGColor;
        button.layer.cornerRadius = 0.0;
        CALayer* edge = nil;
        for (CALayer* candidate in button.layer.sublayers) {
            if ([candidate.name isEqualToString:@"CMTabTopEdge"]) {
                edge = candidate;
                break;
            }
        }
        if (!edge) {
            edge = [CALayer layer];
            edge.name = @"CMTabTopEdge";
            [button.layer addSublayer:edge];
        }
        edge.frame = CGRectMake(
            0.0, std::max<CGFloat>(0.0, button.bounds.size.height - 2.0),
            button.bounds.size.width, 2.0);
        edge.backgroundColor = CMThemeColor(ui::theme::kAccent).CGColor;
        edge.hidden = !active;
        NSMutableParagraphStyle* style = [[NSMutableParagraphStyle alloc] init];
        style.alignment = NSTextAlignmentCenter;
        button.attributedTitle = [[NSAttributedString alloc]
            initWithString:button.title
                attributes:@{
                    NSForegroundColorAttributeName : active
                        ? CMTextPrimaryColor()
                        : CMThemeColor(ui::theme::kTextTertiary),
                    NSFontAttributeName :
                        CMFont(ui::theme::kFontSizeSmall, NSFontWeightMedium),
                    NSParagraphStyleAttributeName : style,
                }];
    }
}

- (void)cmButtonPressed:(NSButton*)sender {
    [self selectIndex:sender.tag];
}

- (void)selectIndex:(NSInteger)index {
    if (index < 0 || index >= static_cast<NSInteger>(_buttons.count)) return;
    if (index == _selectedIndex) return;
    _selectedIndex = index;
    [self cmUpdateHighlighting];
    if (self.target && self.action &&
        [self.target respondsToSelector:self.action]) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
        [self.target performSelector:self.action withObject:self];
#pragma clang diagnostic pop
    }
}

@end

NSColor* CMCaptionColor(const std::string& text, NSColor* fallback) {
    std::array<uint8_t, 4> rgba{};
    if (!ParseCaptionColor(text, rgba)) return fallback;
    return [NSColor colorWithSRGBRed:rgba[0] / 255.0
                               green:rgba[1] / 255.0
                                blue:rgba[2] / 255.0
                               alpha:rgba[3] / 255.0];
}

void CMFillCaptionFontPopup(NSPopUpButton* popup) {
    [popup removeAllItems];
    [popup addItemWithTitle:@"Système (Helvetica Neue)"];
    popup.lastItem.representedObject = @"system";
    [popup.menu addItem:NSMenuItem.separatorItem];
    for (NSString* family in
         [NSFontManager.sharedFontManager.availableFontFamilies
             sortedArrayUsingSelector:@selector
             (localizedCaseInsensitiveCompare:)]) {
        [popup addItemWithTitle:family];
        popup.lastItem.representedObject = family;
    }
}

void CMSelectCaptionFont(NSPopUpButton* popup, const std::string& family) {
    NSString* name = [NSString stringWithUTF8String:family.c_str()] ?: @"";
    NSInteger index = [popup indexOfItemWithRepresentedObject:name];
    if (index < 0) {
        [popup insertItemWithTitle:[name stringByAppendingString:@" (absente)"]
                           atIndex:1];
        [popup itemAtIndex:1].representedObject = name;
        index = 1;
    }
    [popup selectItemAtIndex:index];
}

bool CMChosenCaptionChannels(NSColor* chosen, const std::string& stored,
                             uint8_t& red, uint8_t& green, uint8_t& blue) {
    NSColor* picked = [chosen colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (picked == nil) return false;
    const auto channel = [](CGFloat value) {
        return static_cast<uint8_t>(
            std::lround(std::clamp<CGFloat>(value, 0.0, 1.0) * 255.0));
    };
    red = channel(picked.redComponent);
    green = channel(picked.greenComponent);
    blue = channel(picked.blueComponent);
    NSColor* was = [CMCaptionColor(stored, nil)
        colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return was == nil || channel(was.redComponent) != red ||
           channel(was.greenComponent) != green ||
           channel(was.blueComponent) != blue;
}

@implementation CMScrubNumberField

- (BOOL)cmTakesScrub {
    return self.enabled && self.currentEditor == nil && self.scrubBegan != nil;
}

- (void)resetCursorRects {
    if ([self cmTakesScrub])
        [self addCursorRect:self.bounds cursor:NSCursor.resizeLeftRightCursor];
    else
        [super resetCursorRects];
}

- (void)textDidEndEditing:(NSNotification*)notification {
    [super textDidEndEditing:notification];
    [self.window invalidateCursorRectsForView:self];
}

- (void)mouseDown:(NSEvent*)event {
    if (![self cmTakesScrub]) {
        [super mouseDown:event];
        return;
    }
    NSWindow* window = self.window;
    const NSPoint down = event.locationInWindow;
    BOOL dragging = NO;
    BOOL refused = NO;
    BOOL cancelled = NO;
    const NSEventMask mask = NSEventMaskLeftMouseDragged |
                             NSEventMaskLeftMouseUp | NSEventMaskKeyDown;
    while (true) {
        NSEvent* next = [window nextEventMatchingMask:mask];
        if (next == nil || next.type == NSEventTypeLeftMouseUp) break;
        if (next.type == NSEventTypeKeyDown) {
            if (dragging && next.keyCode == 53) {  // Escape
                cancelled = YES;
                break;
            }
            continue;
        }
        const BOOL fine = (next.modifierFlags & NSEventModifierFlagOption) != 0;
        const BOOL coarse =
            (next.modifierFlags & NSEventModifierFlagShift) != 0;
        if (!dragging) {
            const NSPoint at = next.locationInWindow;
            if (!ui::scrub::IsDrag(at.x - down.x, at.y - down.y)) continue;
            if (!self.scrubBegan()) {
                refused = YES;
                break;
            }
            dragging = YES;
            _scrubbing = YES;
            [NSCursor hide];
            CGAssociateMouseAndMouseCursorPosition(false);
            // The travel that crossed the threshold counts.
            if (self.scrubMoved) self.scrubMoved(at.x - down.x, fine, coarse);
            continue;
        }
        if (self.scrubMoved) self.scrubMoved(next.deltaX, fine, coarse);
    }
    if (dragging) {
        CGAssociateMouseAndMouseCursorPosition(true);
        [NSCursor unhide];
        _scrubbing = NO;
        if (self.scrubEnded) self.scrubEnded(cancelled);
        return;
    }
    if (refused) return;
    // A click: type in the field, its text selected.
    [window makeFirstResponder:self];
}

@end
