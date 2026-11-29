// Original Te Tāone 3000 disk-image backdrop: pale harbour sky, a simple skyline with a needle
// tower, hills and two sailboats. Drawn from vector shapes only; no game or third-party artwork.
#import <AppKit/AppKit.h>

static const CGFloat kW = 920;
static const CGFloat kH = 510;

static NSColor *RGB(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
    return [NSColor colorWithSRGBRed:r green:g blue:b alpha:a];
}

static void FillRect(CGRect rect, NSColor *color) {
    [color setFill];
    NSRectFill(rect);
}

static void FillPath(NSBezierPath *path, NSColor *color) {
    [color setFill];
    [path fill];
}

static void StrokePath(NSBezierPath *path, NSColor *color, CGFloat width) {
    [color setStroke];
    path.lineWidth = width;
    [path stroke];
}

static NSBezierPath *PathFromPoints(NSArray<NSValue *> *points) {
    NSBezierPath *path = [NSBezierPath bezierPath];
    BOOL first = YES;
    for (NSValue *value in points) {
        NSPoint p = value.pointValue;
        if (first) {
            [path moveToPoint:p];
            first = NO;
        } else {
            [path lineToPoint:p];
        }
    }
    [path closePath];
    return path;
}

static void DrawBuilding(CGFloat x, CGFloat y, CGFloat w, CGFloat h, NSColor *left, NSColor *right) {
    FillRect(NSMakeRect(x, y, w, h), left);
    FillRect(NSMakeRect(x + w - 6, y, 6, h), right);
}

static void DrawSailboat(CGFloat x, CGFloat y, CGFloat s) {
    NSColor *sail = RGB(0.965, 0.988, 0.984, 0.96);
    NSColor *hull = RGB(0.13, 0.36, 0.38, 1.0);
    FillPath(PathFromPoints(@[
                 [NSValue valueWithPoint:NSMakePoint(x, y)], [NSValue valueWithPoint:NSMakePoint(x, y + 34 * s)],
                 [NSValue valueWithPoint:NSMakePoint(x + 26 * s, y)]
             ]),
             sail);
    NSBezierPath *small = PathFromPoints(@[
        [NSValue valueWithPoint:NSMakePoint(x - 3 * s, y)], [NSValue valueWithPoint:NSMakePoint(x - 3 * s, y + 12 * s)],
        [NSValue valueWithPoint:NSMakePoint(x - 20 * s, y)]
    ]);
    FillPath(small, sail);
    NSBezierPath *body = [NSBezierPath bezierPath];
    [body moveToPoint:NSMakePoint(x - 22 * s, y - 2 * s)];
    [body lineToPoint:NSMakePoint(x + 28 * s, y - 2 * s)];
    [body lineToPoint:NSMakePoint(x + 20 * s, y - 8 * s)];
    [body lineToPoint:NSMakePoint(x - 14 * s, y - 8 * s)];
    [body closePath];
    FillPath(body, hull);
}

static void DrawArtwork(void) {
    NSGradient *sky = [[NSGradient alloc] initWithStartingColor:RGB(0.796, 0.922, 0.933, 1.0)
                                                    endingColor:RGB(0.910, 0.972, 0.972, 1.0)];
    [sky drawInRect:NSMakeRect(0, 0, kW, kH) angle:-90];

    // Distant hills.
    NSBezierPath *far = [NSBezierPath bezierPath];
    [far moveToPoint:NSMakePoint(0, 190)];
    [far curveToPoint:NSMakePoint(kW / 2, 210) controlPoint1:NSMakePoint(170, 265) controlPoint2:NSMakePoint(330, 195)];
    [far curveToPoint:NSMakePoint(kW, 175) controlPoint1:NSMakePoint(680, 228) controlPoint2:NSMakePoint(810, 200)];
    [far lineToPoint:NSMakePoint(kW, 0)];
    [far lineToPoint:NSMakePoint(0, 0)];
    [far closePath];
    FillPath(far, RGB(0.741, 0.878, 0.878, 1.0));

    // Skyline. The needle tower is the city's one landmark.
    NSColor *pale = RGB(0.878, 0.941, 0.929, 0.96);
    NSColor *edge = RGB(0.678, 0.835, 0.827, 0.96);
    DrawBuilding(150, 92, 78, 150, pale, edge);
    DrawBuilding(252, 132, 92, 180, pale, edge);
    DrawBuilding(365, 118, 82, 145, pale, edge);
    DrawBuilding(470, 126, 92, 196, pale, edge);
    DrawBuilding(585, 98, 76, 152, pale, edge);

    NSBezierPath *needle = PathFromPoints(@[
        [NSValue valueWithPoint:NSMakePoint(430, 108)], [NSValue valueWithPoint:NSMakePoint(456, 108)],
        [NSValue valueWithPoint:NSMakePoint(448, 402)], [NSValue valueWithPoint:NSMakePoint(439, 402)]
    ]);
    FillPath(needle, RGB(0.847, 0.925, 0.910, 0.98));
    NSBezierPath *needleEdge = PathFromPoints(@[
        [NSValue valueWithPoint:NSMakePoint(448, 108)], [NSValue valueWithPoint:NSMakePoint(456, 108)],
        [NSValue valueWithPoint:NSMakePoint(448, 402)]
    ]);
    FillPath(needleEdge, RGB(0.690, 0.843, 0.831, 0.95));
    NSBezierPath *pod = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(434, 330, 22, 9)];
    FillPath(pod, RGB(0.906, 0.957, 0.945, 0.98));
    StrokePath([NSBezierPath bezierPathWithRect:NSMakeRect(443, 402, 2, 34)], RGB(0.66, 0.82, 0.81, 0.9), 2);

    // Near hill and harbour water.
    NSBezierPath *hill = [NSBezierPath bezierPath];
    [hill moveToPoint:NSMakePoint(0, 60)];
    [hill curveToPoint:NSMakePoint(kW / 2, 105) controlPoint1:NSMakePoint(160, 175) controlPoint2:NSMakePoint(330, 60)];
    [hill curveToPoint:NSMakePoint(kW, 55) controlPoint1:NSMakePoint(690, 150) controlPoint2:NSMakePoint(820, 95)];
    [hill lineToPoint:NSMakePoint(kW, 0)];
    [hill lineToPoint:NSMakePoint(0, 0)];
    [hill closePath];
    FillPath(hill, RGB(0.353, 0.686, 0.686, 1.0));

    NSBezierPath *water = [NSBezierPath bezierPath];
    [water moveToPoint:NSMakePoint(0, 30)];
    [water curveToPoint:NSMakePoint(kW / 2, 62) controlPoint1:NSMakePoint(180, 88) controlPoint2:NSMakePoint(330, 22)];
    [water curveToPoint:NSMakePoint(kW, 24) controlPoint1:NSMakePoint(690, 104) controlPoint2:NSMakePoint(830, 46)];
    [water lineToPoint:NSMakePoint(kW, 0)];
    [water lineToPoint:NSMakePoint(0, 0)];
    [water closePath];
    FillPath(water, RGB(0.247, 0.545, 0.553, 1.0));

    DrawSailboat(322, 96, 1.0);
    DrawSailboat(642, 74, 0.85);

    NSDictionary *caption = @{
        NSFontAttributeName : [NSFont systemFontOfSize:15 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName : RGB(0.118, 0.286, 0.306, 1.0)
    };
    NSString *title = @"A little city, ready for your Mac";
    NSSize titleSize = [title sizeWithAttributes:caption];
    [title drawAtPoint:NSMakePoint((kW - titleSize.width) / 2, kH - 42) withAttributes:caption];

    NSDictionary *volume = @{
        NSFontAttributeName : [NSFont systemFontOfSize:12 weight:NSFontWeightMedium],
        NSForegroundColorAttributeName : RGB(0.878, 0.953, 0.945, 0.95)
    };
    NSString *label = @"Te Tāone 3000 Installer";
    NSSize labelSize = [label sizeWithAttributes:volume];
    [label drawAtPoint:NSMakePoint((kW - labelSize.width) / 2, 16) withAttributes:volume];
}

static NSBitmapImageRep *Render(CGFloat scale) {
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                    pixelsWide:(NSInteger)(kW * scale)
                                                                    pixelsHigh:(NSInteger)(kH * scale)
                                                                 bitsPerSample:8
                                                               samplesPerPixel:4
                                                                      hasAlpha:YES
                                                                      isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace
                                                                   bytesPerRow:0
                                                                  bitsPerPixel:0];
    rep.size = NSMakeSize(kW, kH);
    NSGraphicsContext *context = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    [NSGraphicsContext saveGraphicsState];
    [NSGraphicsContext setCurrentContext:context];
    CGContextScaleCTM(context.CGContext, scale, scale);
    DrawArtwork();
    [NSGraphicsContext restoreGraphicsState];
    return rep;
}

static BOOL WritePNG(NSBitmapImageRep *rep, NSString *path) {
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{NSImageCompressionFactor : @1.0}];
    return png != nil && [png writeToFile:path atomically:YES];
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSString *dir = argc > 1 ? [NSString stringWithUTF8String:argv[1]] : @"installer";
        [[NSFileManager defaultManager] createDirectoryAtPath:dir
                                  withIntermediateDirectories:YES
                                                   attributes:nil
                                                        error:NULL];

        NSBitmapImageRep *twice = Render(2.0);
        if (!WritePNG(twice, [dir stringByAppendingPathComponent:@"dmg-background@2x.png"])) return 1;

        NSBitmapImageRep *once = Render(1.0);
        if (!WritePNG(once, [dir stringByAppendingPathComponent:@"dmg-background.png"])) return 1;
    }
    return 0;
}
