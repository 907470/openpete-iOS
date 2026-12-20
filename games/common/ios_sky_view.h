// games/common/ios_sky_view.h - the level-dome sky behind the iOS start screen.
//
// Reads the launcher cache's domes.bin (see launcher_cache.h) and draws the vertex-coloured
// level domes the way the engine's own launcher does: a slow pan, one level held for a while,
// then a crossfade to the next, in random order without repeats.
#import <UIKit/UIKit.h>

@interface OPSkyView : UIView
// Loads a domes.bin. Returns YES when it holds at least one dome (the view then draws).
- (BOOL)loadDomes:(NSString*)path;
@property(nonatomic, readonly) BOOL hasSky;
// Called on the main thread with the level id whenever the level the sky shows changes.
@property(nonatomic, copy) void (^levelChanged)(NSString* levelId);
// Starts the crossfade to the next level now (a tap on the level chip).
- (void)showNext;
- (void)start;
- (void)stop;
@end
