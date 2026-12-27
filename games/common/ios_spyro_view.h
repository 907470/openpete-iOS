// games/common/ios_spyro_view.h - Spyro flying across the iOS start screen.
//
// Plays back animations recorded from the player's own game (Settings > Capture Spyro writes
// Documents/SpyroCapture/spyro_anim_XX.cap and vram.bin; see renderer/player.c). Nothing from
// the game ships in the app: with no capture on the device the view stays hidden.
#import <UIKit/UIKit.h>

@interface OPSpyroView : UIView
// Loads the capture folder. Returns YES when it holds at least one usable animation.
- (BOOL)loadFolder:(NSString*)dir;
@property(nonatomic, readonly) BOOL hasSpyro;
- (void)start;
- (void)stop;
@end
