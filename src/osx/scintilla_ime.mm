// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#import <objc/runtime.h>
#import <wx/osx/private.h>
#import <wx/stc/stc.h>

#include <algorithm>
#include <string_view>
#include <utility>

namespace {
struct ByteRange {
    int start = 0;
    int length = 0;
};

// Cocoa's NSTextInputClient uses UTF-16 code unit offsets (NSRange), whereas
// Scintilla indexes positions by UTF-8 byte offsets.
std::pair<size_t, NSUInteger> utf8_char_step(unsigned char c) {
    if (c < 0x80) return {1, 1};
    if ((c & 0xE0) == 0xC0) return {2, 1};
    if ((c & 0xF0) == 0xE0) return {3, 1};
    if ((c & 0xF8) == 0xF0) return {4, 2}; // UTF-16 surrogate pair
    return {1, 1};
}

NSUInteger utf8_byte_to_utf16(std::string_view text, size_t byte_pos) {
    size_t limit = std::min(byte_pos, text.size());
    NSUInteger utf16 = 0;
    for (size_t i = 0; i < limit; ) {
        auto [char_bytes, char_utf16] = utf8_char_step(static_cast<unsigned char>(text[i]));
        if (i + char_bytes > limit)
            break;
        i += char_bytes;
        utf16 += char_utf16;
    }
    return utf16;
}

size_t utf16_to_utf8_byte(std::string_view text, NSUInteger utf16_pos) {
    NSUInteger utf16 = 0;
    size_t i = 0;
    while (i < text.size() && utf16 < utf16_pos) {
        auto [char_bytes, char_utf16] = utf8_char_step(static_cast<unsigned char>(text[i]));
        if (i + char_bytes > text.size())
            return text.size();
        if (utf16 + char_utf16 > utf16_pos)
            break;
        i += char_bytes;
        utf16 += char_utf16;
    }
    return i;
}

NSRange utf8_range_to_utf16(std::string_view text, size_t start_byte, size_t byte_len) {
    size_t start = std::min(start_byte, text.size());
    size_t len = std::min(byte_len, text.size() - start);
    return NSMakeRange(
        utf8_byte_to_utf16(text, start),
        utf8_byte_to_utf16(text.substr(start, len), len));
}

ByteRange utf16_range_to_utf8(std::string_view text, NSRange utf16_range) {
    size_t start = utf16_to_utf8_byte(text, utf16_range.location);
    size_t len = utf16_to_utf8_byte(text.substr(start), utf16_range.length);
    return {static_cast<int>(start), static_cast<int>(len)};
}
}

// from src/osx/cocoa/window.mm
@interface wxNSView : NSView <NSTextInputClient> { }
@end

@interface IMEState : NSObject
@property (nonatomic) NSRange markedByteRange;
@property (nonatomic) bool undoActive;
@property (nonatomic) bool handledByIME;
@property (nonatomic) bool doCommandCalled;
@property (nonatomic) bool suppressEmulatedKeyDown;
@end

@implementation IMEState
- (id)init {
    self = [super init];
    if (self)
        self.markedByteRange = NSMakeRange(NSNotFound, 0);
    return self;
}
@end

@interface ScintillaNSView : wxNSView <NSTextInputClient>
@property (nonatomic, readonly) wxStyledTextCtrl *stc;
@property (nonatomic, readonly) IMEState *state;
@end

@implementation ScintillaNSView
- (Class)superclass {
    return [wxNSView superclass];
}

- (wxStyledTextCtrl *)stc {
    return static_cast<wxStyledTextCtrl *>(wxWidgetImpl::FindFromWXWidget(self)->GetWXPeer());
}

- (IMEState *)state {
    return objc_getAssociatedObject(self, (__bridge const void *)[IMEState class]);
}

- (void)invalidate {
    self.state.markedByteRange = NSMakeRange(NSNotFound, 0);
    [self.inputContext discardMarkedText];
}

- (void)keyDown:(NSEvent *)event {
    auto state = self.state;
    state.suppressEmulatedKeyDown = false;
    [super keyDown:event];
    state.suppressEmulatedKeyDown = false;
}

- (void)interpretKeyEvents:(NSArray<NSEvent *> *)eventArray {
    auto state = self.state;
    BOOL hadMarkedText = [self hasMarkedText];
    state.handledByIME = false;
    state.doCommandCalled = false;
    [super interpretKeyEvents:eventArray];
    // wxWidgetCocoaImpl::DoHandleKeyEvent emulates a wxEVT_KEY_DOWN when
    // neither doCommandBySelector: nor a direct insertText: sends one.
    // Suppress that emulated event if the IME consumed the key (e.g. Backspace
    // or arrow keys during composition) so Scintilla does not run it twice.
    if (!state.doCommandCalled && (hadMarkedText || state.handledByIME || [self hasMarkedText]))
        state.suppressEmulatedKeyDown = true;
}

- (void)doCommandBySelector:(SEL)aSelector {
    self.state.doCommandCalled = true;
    [super doCommandBySelector:aSelector];
}

#pragma mark - NSTextInputClient

- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)aRange
                                                actualRange:(NSRangePointer)actualRange
{
    return nil;
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    return self.stc->PositionFromPoint(wxPoint(point.x, point.y));
}

- (BOOL)drawsVerticallyForCharacterAtIndex:(NSUInteger)charIndex {
    return NO;
}

- (NSRect)firstRectForCharacterRange:(NSRange)range
                         actualRange:(NSRangePointer)actualRange
{
    auto stc = self.stc;
    if (range.location == NSNotFound)
        return NSZeroRect;

    wxCharBuffer buf = stc->GetTextRaw();
    std::string_view text(buf.data(), buf.length());
    ByteRange bytes = utf16_range_to_utf8(text, range);

    int line = stc->LineFromPosition(bytes.start);
    int height = stc->TextHeight(line);
    auto pt = stc->PointFromPosition(bytes.start);

    int width = 0;
    if (bytes.length > 0) {
        // If the end of the range is on the next line, the range should be
        // truncated to the current line and actualRange should be set to the
        // truncated range
        int endByte = bytes.start + bytes.length;
        int end_line = stc->LineFromPosition(endByte);
        if (end_line > line) {
            endByte = std::max(bytes.start, stc->GetLineEndPosition(line));
            bytes.length = endByte - bytes.start;
            if (actualRange)
                *actualRange = utf8_range_to_utf16(text, bytes.start, bytes.length);
        }

        auto end_pt = stc->PointFromPosition(endByte);
        if (end_pt.y == pt.y && end_pt.x >= pt.x)
            width = end_pt.x - pt.x;
    }

    auto rect = NSMakeRect(pt.x, pt.y, width, height);
    rect = [self convertRect:rect toView:nil];
    return [self.window convertRectToScreen:rect];
}

- (BOOL)hasMarkedText {
    auto r = self.state.markedByteRange;
    return r.location != NSNotFound && r.length > 0;
}

- (void)insertText:(id)str replacementRange:(NSRange)replacementRange {
    self.state.handledByIME = true;
    [self unmarkText];
    [super insertText:str replacementRange:replacementRange];
}

- (NSRange)markedRange {
    auto r = self.state.markedByteRange;
    if (r.location == NSNotFound || r.length == 0)
        return NSMakeRange(NSNotFound, 0);

    wxCharBuffer buf = self.stc->GetTextRaw();
    return utf8_range_to_utf16(std::string_view(buf.data(), buf.length()), r.location, r.length);
}

- (NSRange)selectedRange {
    long from = 0, to = 0;
    self.stc->GetSelection(&from, &to);
    from = std::max<long>(0, from);
    to = std::max(from, to);

    wxCharBuffer buf = self.stc->GetTextRaw();
    return utf8_range_to_utf16(std::string_view(buf.data(), buf.length()), from, to - from);
}

- (void)setMarkedText:(id)str
        selectedRange:(NSRange)range
     replacementRange:(NSRange)replacementRange
{
    if ([str isKindOfClass:[NSAttributedString class]])
        str = [str string];

    auto stc = self.stc;
    auto state = self.state;
    state.handledByIME = true;

    int pos = stc->GetInsertionPoint();
    if (state.markedByteRange.length > 0) {
        pos = state.markedByteRange.location;
        stc->DeleteRange(pos, state.markedByteRange.length);
        stc->SetSelection(pos, pos);
    } else {
        state.undoActive = stc->GetUndoCollection();
        if (state.undoActive)
            stc->SetUndoCollection(false);
    }

    auto utf8 = [str UTF8String];
    auto utf8len = strlen(utf8);
    stc->AddTextRaw(utf8, utf8len);

    state.markedByteRange = NSMakeRange(pos, utf8len);

    stc->SetIndicatorCurrent(1);
    stc->IndicatorFillRange(pos, utf8len);

    // Re-enable undo if we got a zero-length string as that means we're done
    if (!utf8len) {
        state.markedByteRange = NSMakeRange(NSNotFound, 0);
        if (state.undoActive) {
            stc->SetUndoCollection(true);
            state.undoActive = false;
        }
    } else {
        // Range is in UTF-16 code units relative to str
        int start = pos + static_cast<int>(utf8len);
        int length = 0;
        if (range.location != NSNotFound) {
            ByteRange rel = utf16_range_to_utf8(std::string_view(utf8, utf8len), range);
            start = pos + rel.start;
            length = rel.length;
        }
        stc->SetSelection(start, start + length);
    }
}

- (void)unmarkText {
    auto state = self.state;
    state.handledByIME = true;
    if (state.markedByteRange.length > 0) {
        self.stc->DeleteRange(state.markedByteRange.location, state.markedByteRange.length);
        state.markedByteRange = NSMakeRange(NSNotFound, 0);
        if (state.undoActive) {
            self.stc->SetUndoCollection(true);
            state.undoActive = false;
        }
    }
}

- (NSArray *)validAttributesForMarkedText {
    return @[];
}
@end

namespace osx { namespace ime {
void inject(wxStyledTextCtrl *ctrl) {
    id view = (id)ctrl->GetHandle();
    object_setClass(view, [ScintillaNSView class]);

    auto state = [IMEState new];
    objc_setAssociatedObject(view, (__bridge const void *)[IMEState class], state,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    ctrl->Bind(wxEVT_KEY_DOWN, [ctrl](wxKeyEvent &evt) {
        auto scintillaView = (ScintillaNSView *)ctrl->GetHandle();
        if (scintillaView && scintillaView.state.suppressEmulatedKeyDown) {
            scintillaView.state.suppressEmulatedKeyDown = false;
            return;
        }
        evt.Skip();
    });
}

void invalidate(wxStyledTextCtrl *ctrl) {
    [(ScintillaNSView *)ctrl->GetHandle() invalidate];
}

bool process_key_event(wxStyledTextCtrl *ctrl, wxKeyEvent &evt) {
    if (evt.CmdDown()) return false;
    if (![(ScintillaNSView *)ctrl->GetHandle() hasMarkedText]) return false;

    evt.Skip();
    return true;
}

} }
