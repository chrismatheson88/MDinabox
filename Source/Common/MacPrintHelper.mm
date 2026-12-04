#include "MacPrintHelper.h"

#if JUCE_MAC
#import <Cocoa/Cocoa.h>

namespace {

constexpr CGFloat kA4WidthPt = 595.2756;
constexpr CGFloat kA4HeightPt = 841.8898;

NSImage* juceImageToNSImage(const juce::Image& img) {
    if (!img.isValid()) return nil;
    juce::MemoryBlock pngData;
    juce::MemoryOutputStream mos(pngData, false);
    juce::PNGImageFormat png;
    if (!png.writeImageToStream(img, mos) || pngData.getSize() == 0) {
        return nil;
    }
    NSData* data = [NSData dataWithBytes:pngData.getData() length:pngData.getSize()];
    NSImage* nsImg = [[NSImage alloc] initWithData:data];
#if !__has_feature(objc_arc)
    [nsImg autorelease];
#endif
    [nsImg setSize:NSMakeSize(kA4WidthPt, kA4HeightPt)];
    return nsImg;
}

} // namespace

@interface TracksA4PrintView : NSView
@property (nonatomic, strong) NSArray<NSImage*>* pages;
@end

@implementation TracksA4PrintView

#if !__has_feature(objc_arc)
- (void)dealloc {
    [_pages release];
    [super dealloc];
}
#endif

- (BOOL)isFlipped {
    return YES;
}

- (BOOL)knowsPageRange:(NSRangePointer)range {
    range->location = 1;
    range->length = (NSUInteger)[self.pages count];
    return YES;
}

- (NSRect)rectForPage:(NSInteger)page {
    const NSInteger idx = MAX(0, page - 1);
    return NSMakeRect(0.0, (CGFloat)idx * kA4HeightPt, kA4WidthPt, kA4HeightPt);
}

- (void)drawRect:(NSRect)dirtyRect {
    [[NSColor whiteColor] setFill];
    NSRectFill(dirtyRect);

    NSGraphicsContext* ctx = [NSGraphicsContext currentContext];
    ctx.imageInterpolation = NSImageInterpolationHigh;

    const NSUInteger count = [self.pages count];
    for (NSUInteger i = 0; i < count; ++i) {
        NSRect pageRect = NSMakeRect(0.0, (CGFloat)i * kA4HeightPt, kA4WidthPt, kA4HeightPt);
        if (NSIntersectsRect(dirtyRect, pageRect)) {
            NSImage* img = self.pages[i];
            [img drawInRect:pageRect
                   fromRect:NSZeroRect
                  operation:NSCompositingOperationSourceOver
                   fraction:1.0
             respectFlipped:YES
                      hints:nil];
        }
    }
}

@end

namespace tracks {

bool MacPrintHelper::printA4PortraitPages(const std::vector<juce::Image>& pageImages,
                                          const std::string& jobTitle) {
    if (pageImages.empty()) return false;

    @autoreleasepool {
        NSMutableArray<NSImage*>* nsPages = [NSMutableArray arrayWithCapacity:pageImages.size()];
        for (const auto& img : pageImages) {
            NSImage* converted = juceImageToNSImage(img);
            if (converted != nil) {
                [nsPages addObject:converted];
            }
        }
        if ([nsPages count] == 0) return false;

        NSPrintInfo* printInfo = [[NSPrintInfo sharedPrintInfo] copy];
#if !__has_feature(objc_arc)
        [printInfo autorelease];
#endif
        [printInfo setPaperSize:NSMakeSize(kA4WidthPt, kA4HeightPt)];
        [printInfo setOrientation:NSPaperOrientationPortrait];
        [printInfo setTopMargin:0.0];
        [printInfo setBottomMargin:0.0];
        [printInfo setLeftMargin:0.0];
        [printInfo setRightMargin:0.0];
        [printInfo setHorizontalPagination:NSPrintingPaginationModeFit];
        [printInfo setVerticalPagination:NSPrintingPaginationModeAutomatic];
        [printInfo setHorizontallyCentered:YES];
        [printInfo setVerticallyCentered:NO];

        const CGFloat totalH = kA4HeightPt * (CGFloat)[nsPages count];
        TracksA4PrintView* view = [[TracksA4PrintView alloc] initWithFrame:NSMakeRect(0.0, 0.0, kA4WidthPt, totalH)];
#if !__has_feature(objc_arc)
        [view autorelease];
#endif
        view.pages = nsPages;

        NSPrintOperation* op = [NSPrintOperation printOperationWithView:view printInfo:printInfo];
        if (!jobTitle.empty()) {
            [op setJobTitle:[NSString stringWithUTF8String:jobTitle.c_str()]];
        }
        [op setShowsPrintPanel:YES];
        [op setShowsProgressPanel:YES];
        return [op runOperation] ? true : false;
    }
}

} // namespace tracks

#else

namespace tracks {

bool MacPrintHelper::printA4PortraitPages(const std::vector<juce::Image>&, const std::string&) {
    return false;
}

} // namespace tracks

#endif
