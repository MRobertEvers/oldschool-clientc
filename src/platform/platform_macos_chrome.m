#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>

#include "platform_macos_chrome.h"
#include "platform_window.h"

#include "../ui/torirs_chrome_bake.h"
#include "../ui/torirs_chrome_native_colors.h"
#include "../ui/torirs_chrome_picture.h"
#include "../ui/uitree_debug_overlay.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* A wheel with notches moves this many points a notch. */
#define MAC_CHROME_NOTCH_POINTS 40.0

/* ---- painting ------------------------------------------------------------ */

@interface ToriRSMacChromePainter : NSObject
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, id>* fonts;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, id>* images;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, id>* faces;
@end

@implementation ToriRSMacChromePainter
- (instancetype)init
{
    self = [super init];
    self.fonts = [NSMutableDictionary dictionary];
    self.images = [NSMutableDictionary dictionary];
    self.faces = [NSMutableDictionary dictionary];
    return self;
}

- (CTFontRef)fontForFace:(int)face size:(int)size
{
    NSNumber* key = @(((long long)size << 8) | face);
    id font = self.fonts[key];
    unsigned char const* ttf;
    int ttf_size;
    CGFontRef drawn;

    if( font )
        return (__bridge CTFontRef)font;
    ttf = ToriRSChromeGlyphs_UiTtf(face, &ttf_size);
    drawn = (__bridge CGFontRef)self.faces[@((uintptr_t)ttf)];
    if( !drawn )
    {
        CGDataProviderRef bytes =
            CGDataProviderCreateWithData(NULL, ttf, (size_t)ttf_size, NULL);

        drawn = CGFontCreateWithDataProvider(bytes);
        CGDataProviderRelease(bytes);
        assert(drawn);
        self.faces[@((uintptr_t)ttf)] = CFBridgingRelease(drawn);
    }
    font = CFBridgingRelease(CTFontCreateWithGraphicsFont(
        drawn, (CGFloat)size / TORIRS_CHROME_TEXT_SIZE_ONE, NULL, NULL));
    self.fonts[key] = font;
    return (__bridge CTFontRef)font;
}

- (void)setImage:(struct ToriRSChromeImage const*)image
{
    size_t const stride = (size_t)image->w * 4;
    NSData* copy = [NSData dataWithBytes:image->argb length:stride * (size_t)image->h];
    CGDataProviderRef bytes = CGDataProviderCreateWithCFData((__bridge CFDataRef)copy);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);

    self.images[@(image->id)] = CFBridgingRelease(CGImageCreate(
        (size_t)image->w, (size_t)image->h, 8, 32, stride, space,
        (CGBitmapInfo)kCGImageAlphaFirst | kCGBitmapByteOrder32Little, bytes, NULL, false,
        kCGRenderingIntentDefault));
    CGColorSpaceRelease(space);
    CGDataProviderRelease(bytes);
}

static void
mac_colour(CGContextRef context, uint32_t argb)
{
    CGFloat const r = (argb >> 16 & 0xFF) / 255.0;
    CGFloat const g = (argb >> 8 & 0xFF) / 255.0;
    CGFloat const b = (argb & 0xFF) / 255.0;
    CGFloat const a = (argb >> 24) / 255.0;

    CGContextSetRGBFillColor(context, r, g, b, a);
    CGContextSetRGBStrokeColor(context, r, g, b, a);
}

static void
mac_round_path(CGContextRef context, CGRect box, CGFloat radius)
{
    CGFloat const most = MIN(box.size.width, box.size.height) / 2.0;
    CGPathRef path;

    if( radius > most )
        radius = most;
    path = CGPathCreateWithRoundedRect(box, radius, radius, NULL);
    CGContextBeginPath(context);
    CGContextAddPath(context, path);
    CGPathRelease(path);
}

- (void)textInto:(CGContextRef)context args:(int32_t const*)args count:(int)count
{
    int const glyph_count = count - TORIRS_CHROME_OP_TEXT_WORDS;
    CTFontRef font = [self fontForFace:args[0] size:args[1]];
    CGGlyph glyphs[256];
    CGPoint points[256];
    int done = 0;

    mac_colour(context, (uint32_t)args[4]);
    CGContextSetTextMatrix(context, CGAffineTransformMakeScale(1, -1));
    while( done < glyph_count )
    {
        int const n = MIN(glyph_count - done, 256);
        UniChar chars[256];

        for( int i = 0; i < n; i++ )
        {
            int32_t const word = args[TORIRS_CHROME_OP_TEXT_WORDS + done + i];

            chars[i] = (UniChar)(word & 0xFF);
            /* The text matrix turns y round, and the points with it. */
            points[i] = CGPointMake(args[2] + (word >> 8), -args[3]);
        }
        (void)CTFontGetGlyphsForCharacters(font, chars, glyphs, n);
        CTFontDrawGlyphs(font, glyphs, points, (size_t)n, context);
        done += n;
    }
}

- (void)imageInto:(CGContextRef)context args:(int32_t const*)args
{
    CGImageRef image = (__bridge CGImageRef)self.images[@((uint32_t)args[4])];

    /* Not here yet: the picture is painted again when it is. */
    if( !image )
        return;
    CGContextSaveGState(context);
    CGContextSetInterpolationQuality(context, kCGInterpolationNone);
    CGContextSetAlpha(context, args[5] / 255.0);
    CGContextTranslateCTM(context, args[0], args[1] + args[3]);
    CGContextScaleCTM(context, 1, -1);
    CGContextDrawImage(context, CGRectMake(0, 0, args[2], args[3]), image);
    CGContextRestoreGState(context);
}

/** `context` has its origin at the top left and one unit a device pixel. */
- (void)paint:(int32_t const*)words count:(int)count into:(CGContextRef)context
{
    int32_t const* a;
    int n;
    int at = 0;
    int op;

    CGContextSetShouldSmoothFonts(context, false);
    CGContextSetShouldSubpixelPositionFonts(context, false);
    CGContextSaveGState(context);
    while( (op = ToriRSChromePicture_Next(words, count, &at, &a, &n)) != 0 )
    {
        switch( op )
        {
        case TORIRS_CHROME_OP_CLIP:
            CGContextRestoreGState(context);
            CGContextSaveGState(context);
            CGContextClipToRect(context, CGRectMake(a[0], a[1], MAX(a[2], 0), MAX(a[3], 0)));
            break;
        case TORIRS_CHROME_OP_FILL:
            mac_colour(context, (uint32_t)a[5]);
            if( a[4] <= 0 )
            {
                CGContextFillRect(context, CGRectMake(a[0], a[1], a[2], a[3]));
                break;
            }
            mac_round_path(context, CGRectMake(a[0], a[1], a[2], a[3]), a[4]);
            CGContextFillPath(context);
            break;
        case TORIRS_CHROME_OP_STROKE:
        {
            CGFloat const half = a[5] / 2.0;
            CGRect const box = CGRectInset(CGRectMake(a[0], a[1], a[2], a[3]), half, half);

            if( box.size.width <= 0 || box.size.height <= 0 )
                break;
            mac_colour(context, (uint32_t)a[6]);
            CGContextSetLineWidth(context, a[5]);
            if( a[4] <= 0 )
                CGContextStrokeRect(context, box);
            else
            {
                mac_round_path(context, box, MAX(a[4] - half, 0));
                CGContextStrokePath(context);
            }
            break;
        }
        case TORIRS_CHROME_OP_LINE:
            mac_colour(context, (uint32_t)a[5]);
            CGContextSetLineWidth(context, a[4]);
            CGContextBeginPath(context);
            CGContextMoveToPoint(context, a[0], a[1]);
            CGContextAddLineToPoint(context, a[2], a[3]);
            CGContextStrokePath(context);
            break;
        case TORIRS_CHROME_OP_TEXT:
            [self textInto:context args:a count:n];
            break;
        case TORIRS_CHROME_OP_IMAGE:
            [self imageInto:context args:a];
            break;
        default:
            break;
        }
    }
    CGContextRestoreGState(context);
}

- (void)rasterise:(int32_t const*)words count:(int)count w:(int)w h:(int)h argb:(uint32_t*)argb
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(
        argb, (size_t)w, (size_t)h, 8, (size_t)w * 4, space,
        (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);

    assert(context);
    CGColorSpaceRelease(space);
    CGContextClearRect(context, CGRectMake(0, 0, w, h));
    CGContextTranslateCTM(context, 0, h);
    CGContextScaleCTM(context, 1, -1);
    [self paint:words count:count into:context];
    CGContextRelease(context);
}
@end

/* ---- the surfaces -------------------------------------------------------- */

@class ToriRSMacChrome;

@interface ToriRSMacChromeView : NSView
@property(nonatomic, weak) ToriRSMacChrome* chrome;
@property(nonatomic, assign) uint32_t surface;
@property(nonatomic, strong) NSData* words;
@end

void
PlatformMacChrome_StyleTitleBar(void* native_window, uint32_t argb)
{
    NSWindow* const window = (__bridge NSWindow*)native_window;

    assert(native_window);
    window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    window.titlebarAppearsTransparent = YES;
    window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    window.backgroundColor = [NSColor colorWithSRGBRed:(argb >> 16 & 255) / 255.0
                                                 green:(argb >> 8 & 255) / 255.0
                                                  blue:(argb & 255) / 255.0
                                                 alpha:1.0];
}

@interface ToriRSMacChromeChild : NSWindow
@property(nonatomic, assign) BOOL editing;
@end

@interface ToriRSMacChrome : NSObject <NSWindowDelegate>
@property(nonatomic, assign) void* (*nativeWindow)(void*);
@property(nonatomic, assign) void* nativeUser;
@property(nonatomic, weak) NSWindow* parent;
@property(nonatomic, strong) ToriRSMacChromePainter* painter;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, NSWindow*>* windows;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, NSNumber*>* roles;
@property(nonatomic, strong) NSMutableArray<NSData*>* reports;
@property(nonatomic, assign) struct ToriRSChromeFacts facts;
@property(nonatomic, copy) NSString* dump;
@property(nonatomic, assign) BOOL hidden;
@property(nonatomic, assign) NSSize seenSize;
@property(nonatomic, assign) CGFloat seenScale;
- (void)say:(struct ToriRSChromeReport const*)report;
- (CGFloat)scale;
@end

@implementation ToriRSMacChromeChild
/* The game keeps the keyboard until a text field is active. */
- (BOOL)canBecomeKeyWindow
{
    return self.editing;
}
- (BOOL)canBecomeMainWindow
{
    return NO;
}
@end

@implementation ToriRSMacChromeView
- (BOOL)isFlipped
{
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event
{
    (void)event;
    return YES;
}
- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    for( NSTrackingArea* area in [self.trackingAreas copy] )
        [self removeTrackingArea:area];
    [self addTrackingArea:[[NSTrackingArea alloc]
                              initWithRect:NSZeroRect
                                   options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                           NSTrackingActiveAlways | NSTrackingInVisibleRect
                                     owner:self
                                  userInfo:nil]];
}

- (void)drawRect:(NSRect)dirty
{
    CGContextRef context = NSGraphicsContext.currentContext.CGContext;
    CGFloat const scale = self.window.backingScaleFactor;

    (void)dirty;
    if( !self.words )
        return;
    CGContextSaveGState(context);
    CGContextScaleCTM(context, 1.0 / scale, 1.0 / scale);
    [self.chrome.painter paint:self.words.bytes
                         count:(int)(self.words.length / sizeof(int32_t))
                          into:context];
    CGContextRestoreGState(context);
}

- (void)input:(int)kind event:(NSEvent*)event button:(int)button amount:(int)amount
{
    struct ToriRSChromeReport report;
    NSPoint const at = [self convertPoint:event.locationInWindow fromView:nil];
    CGFloat const scale = self.window.backingScaleFactor;

    memset(&report, 0, sizeof(report));
    report.message = TORIRS_CHROME_REPORT_INPUT;
    report.id = self.surface;
    report.kind = kind;
    report.x = (int32_t)floor(at.x * scale);
    report.y = (int32_t)floor(at.y * scale);
    if( self.chrome.parent )
    {
        NSView* content = self.chrome.parent.contentView;
        NSPoint const on_screen = [self.window convertPointToScreen:event.locationInWindow];
        NSPoint const there = [content
            convertPoint:[self.chrome.parent convertPointFromScreen:on_screen]
                fromView:nil];

        report.window_x = (int32_t)floor(there.x * scale);
        report.window_y = (int32_t)floor((content.bounds.size.height - there.y) * scale);
    }
    report.button = button;
    report.amount = amount;
    report.time_ms = (uint32_t)(event.timestamp * 1000.0);
    [self.chrome say:&report];
}

- (void)mouseDown:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_DOWN event:event button:0 amount:0];
}
- (void)mouseDragged:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_MOVE event:event button:0 amount:0];
}
- (void)mouseMoved:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_MOVE event:event button:0 amount:0];
}
- (void)mouseUp:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_UP event:event button:0 amount:0];
}
- (void)rightMouseDown:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_DOWN event:event button:1 amount:0];
}
- (void)rightMouseUp:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_UP event:event button:1 amount:0];
}
- (void)mouseEntered:(NSEvent*)event
{
    (void)event;
}
- (void)mouseExited:(NSEvent*)event
{
    [self input:TORIRS_CHROME_INPUT_LEAVE event:event button:0 amount:0];
}

- (void)scrollWheel:(NSEvent*)event
{
    CGFloat const scale = self.window.backingScaleFactor;
    CGFloat const points = event.hasPreciseScrollingDeltas
                               ? event.scrollingDeltaY
                               : event.scrollingDeltaY * MAC_CHROME_NOTCH_POINTS;
    int const amount = (int)lround(-points * scale);

    if( amount != 0 )
        [self input:TORIRS_CHROME_INPUT_SCROLL event:event button:0 amount:amount];
}

static int
mac_edit_key(unsigned short code)
{
    switch( code )
    {
    case 51:
        return TORIRS_CHROME_KEY_BACKSPACE;
    case 117:
        return TORIRS_CHROME_KEY_DELETE;
    case 123:
        return TORIRS_CHROME_KEY_LEFT;
    case 124:
        return TORIRS_CHROME_KEY_RIGHT;
    case 125:
        return TORIRS_CHROME_KEY_DOWN;
    case 126:
        return TORIRS_CHROME_KEY_UP;
    case 115:
        return TORIRS_CHROME_KEY_HOME;
    case 119:
        return TORIRS_CHROME_KEY_END;
    case 36:
    case 76:
        return TORIRS_CHROME_KEY_ENTER;
    case 53:
        return TORIRS_CHROME_KEY_ESCAPE;
    default:
        return TORIRS_CHROME_KEY_NONE;
    }
}

- (void)keyDown:(NSEvent*)event
{
    struct ToriRSChromeReport report;
    int const key = mac_edit_key(event.keyCode);
    char const* typed = event.characters.UTF8String;

    if( key != TORIRS_CHROME_KEY_NONE )
    {
        [self input:TORIRS_CHROME_INPUT_KEY event:event button:0 amount:key];
        return;
    }
    if( !typed || !typed[0] || (event.modifierFlags & NSEventModifierFlagCommand) )
        return;
    memset(&report, 0, sizeof(report));
    report.message = TORIRS_CHROME_REPORT_INPUT;
    report.id = self.surface;
    report.kind = TORIRS_CHROME_INPUT_TYPED;
    strlcpy(report.text, typed, sizeof(report.text));
    [self.chrome say:&report];
}
@end

@implementation ToriRSMacChrome
- (instancetype)init
{
    char const* hidden = getenv("TORIRS_WINDOW_HIDDEN");
    char const* dump = getenv("TORIRS_CHROME_DUMP");

    self = [super init];
    self.painter = [[ToriRSMacChromePainter alloc] init];
    self.windows = [NSMutableDictionary dictionary];
    self.roles = [NSMutableDictionary dictionary];
    self.reports = [NSMutableArray array];
    self.hidden = hidden && hidden[0] && hidden[0] != '0';
    self.dump = dump && dump[0] ? @(dump) : nil;
    return self;
}

- (void)say:(struct ToriRSChromeReport const*)report
{
    [self.reports addObject:[NSData dataWithBytes:report length:sizeof(*report)]];
}

- (void)say:(int)message surface:(uint32_t)surface w:(int)w h:(int)h
{
    struct ToriRSChromeReport report;

    memset(&report, 0, sizeof(report));
    report.message = message;
    report.id = surface;
    report.w = w;
    report.h = h;
    [self say:&report];
}

- (CGFloat)scale
{
    return self.parent ? self.parent.backingScaleFactor : 1.0;
}

/** Drop one window without a word to C: C asked, or lost it all. */
- (void)dropWindow:(NSNumber*)key
{
    NSWindow* window = self.windows[key];

    window.delegate = nil;
    if( window.parentWindow )
        [window.parentWindow removeChildWindow:window];
    /* Closed, not only ordered out: the window server's half and its pixels
     * are given back by close alone. */
    [window close];
    window.contentView = nil;
    [self.windows removeObjectForKey:key];
    [self.roles removeObjectForKey:key];
}

/** Notice what changed about the client's window. Called every frame. */
- (void)look
{
    NSWindow* now = (__bridge NSWindow*)self.nativeWindow(self.nativeUser);
    struct ToriRSChromeFacts facts;
    struct ToriRSChromeReport report;
    NSRect content;

    if( now != self.parent )
    {
        BOOL const had = self.parent != nil || self.windows.count > 0;

        for( NSNumber* key in self.windows.allKeys )
            [self dropWindow:key];
        self.parent = now;
        _seenSize = NSZeroSize;
        if( had )
            [self say:TORIRS_CHROME_REPORT_RESTART surface:0 w:0 h:0];
    }
    if( !now )
        return;
    content = now.contentView.bounds;
    if( content.size.width < 1 || content.size.height < 1 )
        return;
    /* Asked every frame, so only what is cheap to read is read. */
    if( NSEqualSizes(content.size, _seenSize) && now.backingScaleFactor == _seenScale )
        return;
    _seenSize = content.size;
    _seenScale = now.backingScaleFactor;
    memset(&facts, 0, sizeof(facts));
    facts.window_w = (int32_t)lround(content.size.width * self.scale);
    facts.window_h = (int32_t)lround(content.size.height * self.scale);
    facts.dp_milli = (int32_t)lround(1000.0 * self.scale);
    facts.dark = [[now.effectiveAppearance
                     bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua,
                                                          NSAppearanceNameDarkAqua ]]
        isEqualToString:NSAppearanceNameDarkAqua];
    facts.roles = 1u << TORIRS_CHROME_ROLE_RAIL | 1u << TORIRS_CHROME_ROLE_PAGE |
                  1u << TORIRS_CHROME_ROLE_CARD | 1u << TORIRS_CHROME_ROLE_WINDOW;
    self.facts = facts;
    memset(&report, 0, sizeof(report));
    report.message = TORIRS_CHROME_REPORT_FACTS;
    report.facts = facts;
    [self say:&report];
}

/** The box of a child surface on the screen, which counts from the bottom. */
- (NSRect)screenBox:(struct ToriRSChromeSurfaceWant const*)want
{
    NSView* content = self.parent.contentView;
    CGFloat const scale = self.scale;
    NSRect box = NSMakeRect(
        want->x / scale, content.bounds.size.height - (want->y + want->h) / scale,
        want->w / scale, want->h / scale);

    return [self.parent convertRectToScreen:[content convertRect:box toView:nil]];
}

- (void)openSurface:(struct ToriRSChromeSurfaceWant const*)want
{
    BOOL const own = want->role == TORIRS_CHROME_ROLE_WINDOW;
    CGFloat const scale = self.scale;
    NSRect const box = NSMakeRect(0, 0, want->w / scale, want->h / scale);
    ToriRSMacChromeView* view = [[ToriRSMacChromeView alloc] initWithFrame:box];
    NSWindow* window;

    view.chrome = self;
    view.surface = want->id;
    [view setAccessibilityLabel:@(want->title)];
    if( own )
    {
        window = [[NSWindow alloc]
            initWithContentRect:box
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        window.title = @(want->title);
        PlatformMacChrome_StyleTitleBar((__bridge void*)window, NATIVE_C_RAIL);
        window.delegate = self;
        window.contentMinSize = NSMakeSize(240, 160);
        [window center];
    }
    else
    {
        window = [[ToriRSMacChromeChild alloc] initWithContentRect:[self screenBox:want]
                                                        styleMask:NSWindowStyleMaskBorderless
                                                          backing:NSBackingStoreBuffered
                                                            defer:NO];
        window.opaque = NO;
        window.backgroundColor = NSColor.clearColor;
        window.hasShadow = NO;
    }
    window.releasedWhenClosed = NO;
    window.contentView = view;
    self.windows[@(want->id)] = window;
    self.roles[@(want->id)] = @(want->role);
    if( !self.hidden )
    {
        if( own )
            [window makeKeyAndOrderFront:nil];
        else
        {
            [self.parent addChildWindow:window ordered:NSWindowAbove];
            [window orderFront:nil];
        }
    }
    [self say:TORIRS_CHROME_REPORT_SURFACE_OPENED surface:want->id w:want->w h:want->h];
}

- (void)moveSurface:(struct ToriRSChromeSurfaceWant const*)want window:(NSWindow*)window
{
    NSRect const box = [self screenBox:want];
    BOOL resized;

    /* A window of its own is the person's to place and size. */
    if( want->role == TORIRS_CHROME_ROLE_WINDOW )
    {
        window.title = @(want->title);
        return;
    }
    if( NSEqualRects(box, window.frame) )
        return;
    resized = !NSEqualSizes(box.size, window.frame.size);
    [window setFrame:box display:!resized];
    if( resized )
        [self say:TORIRS_CHROME_REPORT_SURFACE_RESIZED surface:want->id w:want->w h:want->h];
}

- (void)wants:(struct ToriRSChromeSurfaceWant const*)wants count:(int)count
{
    NSMutableSet<NSNumber*>* wanted = [NSMutableSet set];

    for( int i = 0; i < count; i++ )
        [wanted addObject:@(wants[i].id)];
    for( NSNumber* key in self.windows.allKeys )
        if( ![wanted containsObject:key] )
            [self dropWindow:key];
    if( !self.parent )
        return;
    for( int i = 0; i < count; i++ )
    {
        NSWindow* window = self.windows[@(wants[i].id)];

        if( window )
            [self moveSurface:&wants[i] window:window];
        else if( !(self.facts.roles & 1u << wants[i].role) || wants[i].w <= 0 || wants[i].h <= 0 )
            [self say:TORIRS_CHROME_REPORT_SURFACE_REFUSED surface:wants[i].id w:0 h:0];
        else
            [self openSurface:&wants[i]];
    }
}

- (void)windowWillClose:(NSNotification*)note
{
    for( NSNumber* key in self.windows.allKeys )
    {
        if( self.windows[key] != note.object )
            continue;
        self.windows[key].delegate = nil;
        [self.windows removeObjectForKey:key];
        [self.roles removeObjectForKey:key];
        [self say:TORIRS_CHROME_REPORT_SURFACE_CLOSED surface:key.unsignedIntValue w:0 h:0];
    }
}

- (void)windowDidResize:(NSNotification*)note
{
    for( NSNumber* key in self.windows.allKeys )
    {
        NSWindow* window = self.windows[key];
        NSSize const size = window.contentView.bounds.size;
        CGFloat const scale = window.backingScaleFactor;

        if( window == note.object )
            [self say:TORIRS_CHROME_REPORT_SURFACE_RESIZED
                surface:key.unsignedIntValue
                      w:(int)lround(size.width * scale)
                      h:(int)lround(size.height * scale)];
    }
}

- (void)dumpPicture:(struct ToriRSChromePicture const*)picture
{
    static char const* const names[TORIRS_CHROME_ROLE_COUNT] = { "rail",   "page",   "handle",
                                                                 "card",   "window", "screen" };
    int const role = self.roles[@(picture->surface)].intValue;
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:NULL
                      pixelsWide:picture->w
                      pixelsHigh:picture->h
                   bitsPerSample:8
                 samplesPerPixel:4
                        hasAlpha:YES
                        isPlanar:NO
                  colorSpaceName:NSDeviceRGBColorSpace
                     bytesPerRow:picture->w * 4
                    bitsPerPixel:32];
    uint32_t* argb = calloc((size_t)picture->w * (size_t)picture->h, 4);
    unsigned char* out = rep.bitmapData;

    assert(argb);
    [self.painter rasterise:picture->words
                      count:picture->count
                          w:picture->w
                          h:picture->h
                       argb:argb];
    for( int i = 0; i < picture->w * picture->h; i++ )
    {
        out[i * 4 + 0] = (unsigned char)(argb[i] >> 16);
        out[i * 4 + 1] = (unsigned char)(argb[i] >> 8);
        out[i * 4 + 2] = (unsigned char)argb[i];
        out[i * 4 + 3] = (unsigned char)(argb[i] >> 24);
    }
    free(argb);
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
        writeToFile:[self.dump
                        stringByAppendingPathComponent:[NSString stringWithFormat:@"%s.png",
                                                                                  names[role]]]
         atomically:YES];
}
@end

/* ---- the executor -------------------------------------------------------- */

static ToriRSMacChrome*
mac_chrome(void* user)
{
    assert(user);
    assert([NSThread isMainThread]);
    return (__bridge ToriRSMacChrome*)user;
}

static void
mac_surfaces(void* user, struct ToriRSChromeSurfaceWant const* wants, int count)
{
    [mac_chrome(user) wants:wants count:count];
}

static void
mac_picture(void* user, struct ToriRSChromePicture const* picture)
{
    ToriRSMacChrome* chrome = mac_chrome(user);
    ToriRSMacChromeView* view =
        (ToriRSMacChromeView*)chrome.windows[@(picture->surface)].contentView;

    if( !view )
        return;
    view.words = [NSData dataWithBytes:picture->words
                                length:(size_t)picture->count * sizeof(int32_t)];
    view.needsDisplay = YES;
    if( chrome.dump )
        [chrome dumpPicture:picture];
}

static void
mac_image(void* user, struct ToriRSChromeImage const* image)
{
    ToriRSMacChrome* chrome = mac_chrome(user);

    [chrome.painter setImage:image];
    for( NSWindow* window in chrome.windows.allValues )
        window.contentView.needsDisplay = YES;
}

static void
mac_edit(void* user, struct ToriRSChromeEdit const* edit)
{
    ToriRSMacChrome* chrome = mac_chrome(user);
    NSWindow* field = edit->surface ? chrome.windows[@(edit->surface)] : nil;

    for( NSWindow* window in chrome.windows.allValues )
        if( [window isKindOfClass:[ToriRSMacChromeChild class]] )
            ((ToriRSMacChromeChild*)window).editing = window == field;
    if( chrome.hidden )
        return;
    if( field && !field.isKeyWindow )
    {
        [field makeKeyWindow];
        [field makeFirstResponder:field.contentView];
    }
    /* The keyboard goes back to the game, unless the person is elsewhere. */
    else if( !field && [NSApp.keyWindow isKindOfClass:[ToriRSMacChromeChild class]] )
        [chrome.parent makeKeyWindow];
}

static void
mac_ask(void* user, struct ToriRSChromeAsk const* ask)
{
    ToriRSMacChrome* chrome = mac_chrome(user);
    struct ToriRSChromeReport report;

    memset(&report, 0, sizeof(report));
    report.message = TORIRS_CHROME_REPORT_ANSWER;
    report.id = ask->id;
    report.kind = TORIRS_CHROME_ANSWER_CANNOT;
    if( ask->kind == TORIRS_CHROME_ASK_CLIPBOARD_READ )
    {
        NSString* text = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];

        report.kind = TORIRS_CHROME_ANSWER_OK;
        if( text )
            strlcpy(report.text, text.UTF8String, sizeof(report.text));
    }
    else if( ask->kind == TORIRS_CHROME_ASK_OPEN_URL )
    {
        NSURL* url = [NSURL URLWithString:@(ask->text)];

        /* The web and nothing else: a page must not start a program. */
        if( [url.scheme isEqualToString:@"https"] && [NSWorkspace.sharedWorkspace openURL:url] )
            report.kind = TORIRS_CHROME_ANSWER_OK;
    }
    [chrome say:&report];
}

static int
mac_take(void* user, struct ToriRSChromeReport* out)
{
    ToriRSMacChrome* chrome = mac_chrome(user);

    [chrome look];
    if( chrome.reports.count == 0 )
        return 0;
    [chrome.reports[0] getBytes:out length:sizeof(*out)];
    [chrome.reports removeObjectAtIndex:0];
    return 1;
}

static void
mac_close(void* user)
{
    ToriRSMacChrome* chrome = CFBridgingRelease(user);

    for( NSNumber* key in chrome.windows.allKeys )
        [chrome dropWindow:key];
}

struct ToriRSChromeExecutor
PlatformMacChrome_Executor(void* (*native_window)(void* user), void* user)
{
    ToriRSMacChrome* chrome = [[ToriRSMacChrome alloc] init];
    struct ToriRSChromeExecutor executor = {
        .surfaces = mac_surfaces,
        .picture = mac_picture,
        .image = mac_image,
        .edit = mac_edit,
        .ask = mac_ask,
        .take = mac_take,
        .close = mac_close,
    };

    assert(native_window);
    chrome.nativeWindow = native_window;
    chrome.nativeUser = user;
    executor.user = (void*)CFBridgingRetain(chrome);
    return executor;
}

void
PlatformMacChrome_Rasterise(
    struct ToriRSChromePicture const* picture, struct ToriRSChromeImage const* images,
    int image_count, uint32_t* argb)
{
    ToriRSMacChromePainter* painter = [[ToriRSMacChromePainter alloc] init];

    assert(picture);
    assert(argb);
    for( int i = 0; i < image_count; i++ )
        [painter setImage:&images[i]];
    [painter rasterise:picture->words count:picture->count w:picture->w h:picture->h argb:argb];
}

#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
static void*
mac_client_window(void* user)
{
    return PlatformWindow_NativeWindowHandle(user);
}

struct ToriRSChromeExecutor
PlatformWindow_ChromeExecutor(struct PlatformWindow* platform)
{
    assert(platform);
    return PlatformMacChrome_Executor(mac_client_window, platform);
}
#endif
