// macOS host front end. Only the window and its controls live in AppKit.
// The Activity owns state and determines the next frame after each click.
#import <AppKit/AppKit.h>

#include "android/activity_host.h"

using ps5droid::android::ActivityResult;

@interface ActivityWindow : NSObject <NSWindowDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) NSScrollView* scroll;
@property(nonatomic) unsigned choice;
@property(nonatomic) BOOL closed;
@end

@implementation ActivityWindow
- (instancetype)init {
    self = [super init];
    if (self) {
        _window = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, 480, 380)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        _window.releasedWhenClosed = NO;
        _window.delegate = self;
        _window.minSize = NSMakeSize(320, 220);
        _scroll = [NSScrollView new];
        _scroll.hasVerticalScroller = YES;
        _scroll.hasHorizontalScroller = YES;
        _scroll.autohidesScrollers = YES;
        _scroll.drawsBackground = NO;
        _window.contentView = _scroll;
        [_window center];
    }
    return self;
}

- (void)windowWillClose:(NSNotification*)notification {
    self.closed = YES;
}

- (void)click:(NSButton*)sender {
    self.choice = static_cast<unsigned>(sender.tag);
}

- (unsigned)show:(const ActivityResult&)frame {
    unsigned previous = self.choice;
    self.choice = 0;
    self.window.title = frame.title.empty() ? @(frame.activity.c_str()) : @(frame.title.c_str());
    NSStackView* stack = [NSStackView new];
    stack.orientation = frame.vertical ? NSUserInterfaceLayoutOrientationVertical
                                       : NSUserInterfaceLayoutOrientationHorizontal;
    stack.alignment = frame.vertical ? NSLayoutAttributeCenterX : NSLayoutAttributeCenterY;
    stack.spacing = 14;
    stack.edgeInsets = NSEdgeInsetsMake(24, 24, 24, 24);
    NSButton* focus = nil;
    for (const auto& item : frame.widgets) {
        NSString* text = @(item.text.c_str());
        if (item.button) {
            NSButton* button = [NSButton buttonWithTitle:text target:self action:@selector(click:)];
            button.tag = item.action;
            button.enabled = item.action != 0;
            button.controlSize = NSControlSizeRegular;
            [button.widthAnchor constraintGreaterThanOrEqualToConstant:120].active = YES;
            [stack addArrangedSubview:button];
            if (button.enabled && (!focus || item.action == previous))
                focus = button;
        } else {
            NSTextField* label = [NSTextField labelWithString:text];
            label.selectable = YES;
            label.font = [NSFont systemFontOfSize:21 weight:NSFontWeightMedium];
            [stack addArrangedSubview:label];
        }
    }
    NSSize size = stack.fittingSize;
    if (!self.scroll.documentView) {
        CGFloat available = self.window.screen.visibleFrame.size.height * 0.85;
        [self.window setContentSize:NSMakeSize(480, MIN(available, MAX(240, size.height)))];
        [self.window center];
    }
    size.width = MAX(size.width, self.scroll.contentSize.width);
    size.height = MAX(size.height, self.scroll.contentSize.height);
    stack.frame = NSMakeRect(0, 0, size.width, size.height);
    stack.autoresizingMask = NSViewMinXMargin | NSViewMaxXMargin;
    NSPoint origin = self.scroll.contentView.bounds.origin;
    if (!self.scroll.documentView && !stack.isFlipped)
        origin.y = MAX(0, size.height - self.scroll.contentSize.height);
    self.scroll.documentView = stack;
    [stack scrollPoint:origin];
    [self.window makeKeyAndOrderFront:nil];
    if (focus)
        [self.window makeFirstResponder:focus];
    while (!self.choice && !self.closed) {
        @autoreleasepool {
            NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                untilDate:NSDate.distantFuture
                                                   inMode:NSDefaultRunLoopMode
                                                  dequeue:YES];
            if (event.type == NSEventTypeKeyDown &&
                (event.keyCode == 53 ||
                 ((event.modifierFlags & NSEventModifierFlagCommand) &&
                  ([event.charactersIgnoringModifiers isEqualToString:@"q"] ||
                   [event.charactersIgnoringModifiers isEqualToString:@"w"])))) {
                [self.window close];
            } else if (event)
                [NSApp sendEvent:event];
            [NSApp updateWindows];
        }
    }
    return self.closed ? 0 : self.choice;
}
@end

int run_activity_window(const std::string& path) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        ActivityWindow* controller = [ActivityWindow new];
        auto result =
            ps5droid::android::run_activity(path, [controller](const ActivityResult& frame) {
                @autoreleasepool {
                    return [controller show:frame];
                }
            });
        if (!result.error.empty()) {
            fprintf(stderr, "Activity failed: %s\n", result.error.c_str());
            return 1;
        }
        return 0;
    }
}
