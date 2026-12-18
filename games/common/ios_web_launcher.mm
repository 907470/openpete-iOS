// games/common/ios_web_launcher.mm - the iOS start screen as a web page (ios_web/spyro/) in a WKWebView.
//
// An alternative to ios_launcher.mm with the same entry points (ios_launcher.h), chosen at configure
// time with -DOPENPETE_IOS_WEB_LAUNCHER=ON. The page draws; this file owns everything else: the disc
// folder, the memory cards, the logs, the document picker and share sheet, the game controller, and
// ending the start screen when Play is pressed. The page talks to it through one message handler,
// "openpete" ({id, cmd, args}; the reply comes back as window.__reply(id, ok, value)). Pictures come
// through a URL scheme, openpete-art://disc/<tag> (the bundled disc scan) and openpete-art://hero/<tag>
// (Artwork/<tag>.jpg), so the page never reads the file system itself.
// Like ios_launcher.mm it runs inside SDL's main() on the main thread and spins the run loop until Play.
#import <UIKit/UIKit.h>
#import <WebKit/WebKit.h>
#import <GameController/GameController.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <string>
#include "ios_launcher.h"
#include "openpete_identify.h"
#include "openpete_psx.h"
#include "ios_launcher_settings.inc.h"

static NSString* const kDiscKey = @"OpenPeteLauncherDisc";
static NSString* const kLastKey = @"OpenPeteLauncherLastGame";
static NSString* const kResKey = @"OpenPeteResolution";
static NSString* const kSGDBKey = @"OpenPeteSGDBKey";
static const unsigned long long kCardSize = 128 * 1024;

static NSDictionary* gameInfo(NSString* tag, NSString* title, NSString* year, NSString* app, NSString* accent,
                              NSString* ink, NSString* top, NSString* bottom) {
    return @{ @"tag" : tag, @"title" : title, @"year" : year, @"appName" : app, @"accent" : accent,
              @"ink" : ink, @"top" : top, @"bottom" : bottom };
}

static NSArray<NSDictionary*>* allGames(void) {
    return @[
        gameInfo(@"spyro1", @"Spyro the Dragon", @"1998", @"OpenPete Spyro 1", @"#D9B04A", @"#1A1405", @"#1B2550", @"#090C1C"),
        gameInfo(@"spyro2", @"Spyro 2: Ripto's Rage!", @"1999", @"OpenPete Spyro 2", @"#E8DDBE", @"#2A1A2C", @"#4A2552", @"#170C1A"),
        gameInfo(@"spyro3", @"Spyro: Year of the Dragon", @"2000", @"OpenPete Spyro 3", @"#F2D400", @"#1E1500", @"#2E1866", @"#0F0820"),
    ];
}

static NSArray<NSDictionary*>* resolutionChoices(void) {
    return @[ @[ @"", @"Screen (default)" ], @[ @"1", @"1× original" ], @[ @"2", @"2×" ], @[ @"3", @"3×" ], @[ @"4", @"4×" ] ];
}

static NSString* currentResolution(void) {
    return [NSUserDefaults.standardUserDefaults stringForKey:kResKey] ?: @"";
}

static NSArray<NSString*>* cueReferences(NSString* cuePath) {
    NSString* text = [NSString stringWithContentsOfFile:cuePath encoding:NSUTF8StringEncoding error:nil]
                  ?: [NSString stringWithContentsOfFile:cuePath encoding:NSISOLatin1StringEncoding error:nil];
    NSMutableArray* names = [NSMutableArray array];
    for (NSString* raw in [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        NSString* line = [raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (![line.uppercaseString hasPrefix:@"FILE "]) continue;
        NSRange a = [line rangeOfString:@"\""], b = [line rangeOfString:@"\"" options:NSBackwardsSearch];
        NSString* name = (a.location != NSNotFound && b.location > a.location)
            ? [line substringWithRange:NSMakeRange(a.location + 1, b.location - a.location - 1)]
            : [line componentsSeparatedByString:@" "][1];
        [names addObject:name.lastPathComponent];
    }
    return names;
}

// Serves the pictures the page asks for (see the file comment).
@interface OPArtScheme : NSObject <WKURLSchemeHandler>
@property(nonatomic) NSString* artDir;
@end
@implementation OPArtScheme
- (void)webView:(WKWebView*)webView startURLSchemeTask:(id<WKURLSchemeTask>)task {
    NSURL* url = task.request.URL;
    NSString* kind = url.host, *tag = url.lastPathComponent;
    NSString* path = nil, *mime = @"image/png";
    if ([tag rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@"/.\\"]].location == NSNotFound) {
        if ([kind isEqualToString:@"disc"]) {
            path = [NSBundle.mainBundle pathForResource:[@"disc_" stringByAppendingString:tag] ofType:@"png"];
        } else if ([kind isEqualToString:@"hero"]) {
            for (NSString* ext in @[ @"jpg", @"jpeg", @"png", @"webp" ]) {
                NSString* p = [self.artDir stringByAppendingPathComponent:[tag stringByAppendingPathExtension:ext]];
                if ([NSFileManager.defaultManager fileExistsAtPath:p]) {
                    path = p; mime = [ext isEqualToString:@"png"] ? @"image/png" : [ext isEqualToString:@"webp"] ? @"image/webp" : @"image/jpeg";
                    break;
                }
            }
        }
    }
    NSData* data = path ? [NSData dataWithContentsOfFile:path] : nil;
    if (!data) {
        [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorFileDoesNotExist userInfo:nil]];
        return;
    }
    NSURLResponse* r = [[NSURLResponse alloc] initWithURL:url MIMEType:mime expectedContentLength:(NSInteger)data.length textEncodingName:nil];
    [task didReceiveResponse:r];
    [task didReceiveData:data];
    [task didFinish];
}
- (void)webView:(WKWebView*)webView stopURLSchemeTask:(id<WKURLSchemeTask>)task {}
@end

@interface OPWebLauncher : UIViewController <WKScriptMessageHandler, WKNavigationDelegate, UIDocumentPickerDelegate>
@property(nonatomic) NSString* gamesDir, *savesDir, *logsDir;
@property(nonatomic) NSString* chosen;
@property(nonatomic) BOOL done;
@property(nonatomic) WKWebView* web;
@property(nonatomic) NSArray<NSDictionary*>* games;
@property(nonatomic) NSArray<NSString*>* discs;
@property(nonatomic) NSMutableDictionary<NSString*, NSString*>* discGame;   // disc path -> game tag, "" unknown
@property(nonatomic) NSMutableDictionary<NSString*, NSString*>* picked;     // game tag -> disc path
@property(nonatomic) NSInteger mine;
@property(nonatomic) BOOL allGames;
@property(nonatomic) NSInteger importSlot;                                   // 0 = disc images, 1/2 = memory card
@property(nonatomic) NSNumber* pendingId;                                    // the command waiting on the picker
@property(nonatomic) NSInteger artStamp;
@end

@implementation OPWebLauncher

- (void)viewDidLoad {
    [super viewDidLoad];
    self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    self.view.backgroundColor = [UIColor colorWithRed:0.082 green:0.063 blue:0.141 alpha:1];
    self.games = allGames();
    NSString* tag = [NSBundle.mainBundle.bundleIdentifier componentsSeparatedByString:@"."].lastObject;
    self.allGames = [tag isEqualToString:@"all"];
    self.mine = 0;
    for (NSUInteger i = 0; i < self.games.count; i++)
        if ([self.games[i][@"tag"] isEqualToString:tag]) self.mine = (NSInteger)i;
    if (self.allGames) {
        NSString* last = [NSUserDefaults.standardUserDefaults stringForKey:kLastKey];
        for (NSUInteger i = 0; i < self.games.count; i++)
            if ([self.games[i][@"tag"] isEqualToString:last]) self.mine = (NSInteger)i;
    }
    self.picked = [NSMutableDictionary dictionary];
    self.discGame = [NSMutableDictionary dictionary];
    [self reload];

    WKWebViewConfiguration* cfg = [WKWebViewConfiguration new];
    OPArtScheme* art = [OPArtScheme new];
    art.artDir = [self artDir];
    [cfg setURLSchemeHandler:art forURLScheme:@"openpete-art"];
    [cfg.userContentController addScriptMessageHandler:self name:@"openpete"];
    self.web = [[WKWebView alloc] initWithFrame:self.view.bounds configuration:cfg];
    self.web.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.web.opaque = NO;
    self.web.backgroundColor = self.view.backgroundColor;
    self.web.scrollView.scrollEnabled = NO;
    self.web.scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    self.web.navigationDelegate = self;
    [self.view addSubview:self.web];
    NSURL* dir = [NSBundle.mainBundle.resourceURL URLByAppendingPathComponent:@"launcher" isDirectory:YES];
    [self.web loadFileURL:[dir URLByAppendingPathComponent:@"index.html"] allowingReadAccessToURL:dir];

    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(controllerAppeared)
                                                 name:GCControllerDidConnectNotification object:nil];
    [self controllerAppeared];
}

- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }

// Only the bundled page may load; a link out is refused.
- (void)webView:(WKWebView*)w decidePolicyForNavigationAction:(WKNavigationAction*)a decisionHandler:(void (^)(WKNavigationActionPolicy))h {
    h(a.request.URL.isFileURL || [a.request.URL.scheme isEqualToString:@"about"] ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

// ---- Files (the same rules as ios_launcher.mm) ----

- (NSString*)artDir {
    NSString* d = [self.gamesDir.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"Artwork"];
    [NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];
    return d;
}

- (NSString*)discKey:(NSString*)tag {
    return self.allGames ? [kDiscKey stringByAppendingFormat:@".%@", tag] : kDiscKey;
}

- (NSString*)cardPath:(NSInteger)slot {
    return [self.savesDir stringByAppendingPathComponent:[NSString stringWithFormat:@"card%ld.mcr", (long)slot]];
}

- (BOOL)plays:(NSInteger)i { return self.allGames || i == self.mine; }

- (NSArray<NSString*>*)missingTracks:(NSString*)disc {
    if (![disc.pathExtension.lowercaseString isEqualToString:@"cue"]) return @[];
    NSMutableArray* missing = [NSMutableArray array];
    for (NSString* r in cueReferences(disc))
        if (![NSFileManager.defaultManager fileExistsAtPath:[self.gamesDir stringByAppendingPathComponent:r]])
            [missing addObject:r];
    return missing;
}

- (NSString*)gameOfDisc:(NSString*)disc {
    char serial[32];
    if ([self missingTracks:disc].count || openpete_psx_read_disc_serial(disc.fileSystemRepresentation, serial, sizeof serial) != 0)
        return @"";
    const char* gid = openpete_game_for_serial(serial);
    return gid ? [[NSString stringWithUTF8String:gid] stringByReplacingOccurrencesOfString:@"-" withString:@""] : @"";
}

- (NSArray<NSString*>*)discsForTag:(NSString*)tag {
    NSMutableArray* out = [NSMutableArray array];
    for (NSString* d in self.discs) {
        NSString* t = self.discGame[d];
        if (!t.length || [t isEqualToString:tag]) [out addObject:d];
    }
    return out;
}

- (void)reload {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSArray* names = [[fm contentsOfDirectoryAtPath:self.gamesDir error:nil] sortedArrayUsingSelector:@selector(localizedStandardCompare:)];
    NSMutableSet* referenced = [NSMutableSet set];
    for (NSString* n in names)
        if ([n.pathExtension.lowercaseString isEqualToString:@"cue"])
            for (NSString* r in cueReferences([self.gamesDir stringByAppendingPathComponent:n]))
                [referenced addObject:r.lowercaseString];
    NSMutableArray* discs = [NSMutableArray array];
    NSSet* exts = [NSSet setWithArray:@[ @"cue", @"bin", @"iso", @"img" ]];
    for (NSString* n in names) {
        if ([n hasPrefix:@"."] || ![exts containsObject:n.pathExtension.lowercaseString]) continue;
        if ([referenced containsObject:n.lowercaseString]) continue;   // a .cue's track, shown as the .cue
        [discs addObject:[self.gamesDir stringByAppendingPathComponent:n]];
    }
    self.discs = discs;
    for (NSString* d in discs)
        if (!self.discGame[d]) self.discGame[d] = [self gameOfDisc:d];
    for (NSDictionary* g in self.games) {
        NSString* tag = g[@"tag"];
        NSArray* mine = [self discsForTag:tag];
        NSString* saved = [NSUserDefaults.standardUserDefaults stringForKey:[self discKey:tag]];
        NSString* pick = nil;
        for (NSString* d in mine) if ([d.lastPathComponent isEqualToString:saved]) pick = d;
        if (!pick && [mine containsObject:self.picked[tag]]) pick = self.picked[tag];
        if (!pick) pick = mine.firstObject;
        if (pick) self.picked[tag] = pick; else [self.picked removeObjectForKey:tag];
    }
}

- (void)remember:(NSString*)disc tag:(NSString*)tag {
    self.picked[tag] = disc;
    [NSUserDefaults.standardUserDefaults setObject:disc.lastPathComponent forKey:[self discKey:tag]];
}

// ---- State for the page ----

- (NSDictionary*)state {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSMutableArray* games = [NSMutableArray array];
    for (NSUInteger i = 0; i < self.games.count; i++) {
        NSMutableDictionary* g = [self.games[i] mutableCopy];
        NSString* tag = g[@"tag"];
        NSString* disc = self.picked[tag];
        NSMutableArray* names = [NSMutableArray array];
        for (NSString* d in [self discsForTag:tag]) [names addObject:d.lastPathComponent];
        g[@"owned"] = @([self plays:(NSInteger)i]);
        g[@"discs"] = names;
        g[@"picked"] = disc.lastPathComponent ?: NSNull.null;
        g[@"missing"] = disc ? [self missingTracks:disc] : @[];
        BOOL art = NO;
        for (NSString* ext in @[ @"jpg", @"jpeg", @"png", @"webp" ])
            if ([fm fileExistsAtPath:[[self artDir] stringByAppendingPathComponent:[tag stringByAppendingPathExtension:ext]]]) art = YES;
        g[@"hasArt"] = @(art);
        [games addObject:g];
    }
    NSMutableArray* cards = [NSMutableArray array];
    for (NSInteger slot = 1; slot <= 2; slot++) {
        NSDictionary* a = [fm attributesOfItemAtPath:[self cardPath:slot] error:nil];
        [cards addObject:@{ @"slot" : @(slot),
            @"modified" : a ? [NSDateFormatter localizedStringFromDate:a.fileModificationDate dateStyle:NSDateFormatterMediumStyle
                                                              timeStyle:NSDateFormatterShortStyle] : NSNull.null }];
    }
    NSMutableArray* settings = [NSMutableArray array];
    [settings addObject:@{ @"key" : @"resolution", @"label" : @"Resolution", @"value" : currentResolution(), @"choices" : resolutionChoices(),
        @"hint" : @"How many pixels the 3D scene is drawn with. Screen is your phone's full size and the heaviest; 2× or 3× is much lighter." }];
    for (NSDictionary* d in opSettingDefs())
        [settings addObject:@{ @"key" : d[@"key"], @"label" : d[@"label"], @"value" : opSettingValue(d[@"key"]), @"choices" : d[@"choices"], @"hint" : d[@"hint"] }];
    return @{ @"settings" : settings, @"version" : NSBundle.mainBundle.infoDictionary[@"CFBundleShortVersionString"] ?: @"?",
              @"appName" : NSBundle.mainBundle.infoDictionary[@"CFBundleName"] ?: @"OpenPete",
              @"games" : games, @"shown" : @(self.mine), @"mineTitle" : self.games[self.mine][@"title"],
              @"cards" : cards, @"resolution" : currentResolution(), @"resolutions" : resolutionChoices(),
              @"hasKey" : @([[NSUserDefaults.standardUserDefaults stringForKey:kSGDBKey] length] > 0),
              @"artStamp" : @(self.artStamp) };
}

// ---- Messages from the page ----

- (void)reply:(NSNumber*)i ok:(BOOL)ok value:(id)value {
    NSData* json = [NSJSONSerialization dataWithJSONObject:@[ i, @(ok), value ?: NSNull.null ] options:0 error:nil];
    NSString* args = [[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding];
    // args is a JSON array: "[1,true,{…}]" spreads into the call.
    [self.web evaluateJavaScript:[NSString stringWithFormat:@"window.__reply(...%@)", args] completionHandler:nil];
}

- (void)withState:(NSNumber*)i alert:(NSDictionary*)alert {
    NSMutableDictionary* out = [NSMutableDictionary dictionaryWithObject:[self state] forKey:@"state"];
    if (alert) out[@"alert"] = alert;
    [self reply:i ok:YES value:out];
}

- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m {
    if (![m.body isKindOfClass:NSDictionary.class] || m.frameInfo.request.URL.isFileURL == NO) return;
    NSNumber* i = m.body[@"id"];
    NSString* cmd = m.body[@"cmd"];
    NSDictionary* a = [m.body[@"args"] isKindOfClass:NSDictionary.class] ? m.body[@"args"] : @{};
    if (![i isKindOfClass:NSNumber.class] || ![cmd isKindOfClass:NSString.class]) return;
    NSString* tag = [a[@"tag"] isKindOfClass:NSString.class] ? a[@"tag"] : nil;
    NSDictionary* game = nil;
    for (NSDictionary* g in self.games) if ([g[@"tag"] isEqualToString:tag]) game = g;

    if ([cmd isEqualToString:@"state"]) { [self reply:i ok:YES value:[self state]]; return; }
    if ([cmd isEqualToString:@"set_resolution"]) {
        NSString* v = [a[@"value"] isKindOfClass:NSString.class] ? a[@"value"] : @"";
        BOOL known = NO;
        for (NSArray* c in resolutionChoices()) if ([c[0] isEqualToString:v]) known = YES;
        if (known) [NSUserDefaults.standardUserDefaults setObject:v forKey:kResKey];
        [self withState:i alert:nil]; return;
    }
    if ([cmd isEqualToString:@"set_setting"]) {
        NSString* k = [a[@"key"] isKindOfClass:NSString.class] ? a[@"key"] : @"";
        NSString* v = [a[@"value"] isKindOfClass:NSString.class] ? a[@"value"] : @"";
        if ([k isEqualToString:@"resolution"]) {
            for (NSArray* c in resolutionChoices())
                if ([c[0] isEqualToString:v]) [NSUserDefaults.standardUserDefaults setObject:v forKey:kResKey];
        } else {
            opSettingSet(k, v);
        }
        [self withState:i alert:nil]; return;
    }
    if ([cmd isEqualToString:@"reset_settings"]) { opSettingsReset(); [self withState:i alert:nil]; return; }
    if ([cmd isEqualToString:@"set_key"]) {
        NSString* k = [a[@"key"] isKindOfClass:NSString.class] ? a[@"key"] : @"";
        [NSUserDefaults.standardUserDefaults setObject:k forKey:kSGDBKey];
        [self withState:i alert:nil]; return;
    }
    if ([cmd isEqualToString:@"select_disc"] && game) {
        NSString* name = [a[@"disc"] isKindOfClass:NSString.class] ? a[@"disc"] : @"";
        for (NSString* d in [self discsForTag:tag])
            if ([d.lastPathComponent isEqualToString:name]) [self remember:d tag:tag];
        [self withState:i alert:nil]; return;
    }
    if ([cmd isEqualToString:@"play"] && game) {
        NSInteger idx = (NSInteger)[self.games indexOfObject:game];
        NSString* disc = self.picked[tag];
        if (![self plays:idx] || !disc || [self missingTracks:disc].count) { [self withState:i alert:nil]; return; }
        [self remember:disc tag:tag];
        [NSUserDefaults.standardUserDefaults setObject:tag forKey:kLastKey];
        self.chosen = disc;
        self.done = YES;
        return;
    }
    if ([cmd isEqualToString:@"add_discs"]) { [self pickFiles:0 reply:i]; return; }
    if ([cmd isEqualToString:@"import_card"]) {
        NSInteger slot = [a[@"slot"] integerValue];
        if (slot < 1 || slot > 2) { [self reply:i ok:NO value:@"no such card"]; return; }
        [self pickFiles:slot reply:i]; return;
    }
    if ([cmd isEqualToString:@"export_cards"]) {
        NSMutableArray* items = [NSMutableArray array];
        for (NSInteger slot = 1; slot <= 2; slot++)
            if ([NSFileManager.defaultManager fileExistsAtPath:[self cardPath:slot]])
                [items addObject:[NSURL fileURLWithPath:[self cardPath:slot]]];
        if (!items.count) { [self withState:i alert:@{ @"title" : @"No saves yet", @"message" : @"The game makes its memory cards the first time it saves." }]; return; }
        [self share:items reply:i]; return;
    }
    if ([cmd isEqualToString:@"share_log"]) {
        NSArray* names = [[NSFileManager.defaultManager contentsOfDirectoryAtPath:self.logsDir error:nil] sortedArrayUsingSelector:@selector(compare:)];
        NSMutableArray* stamps = [NSMutableArray array];   // this launch's pair is the newest; share the run before it
        for (NSString* n in names)
            if ([n hasSuffix:@".log"] && n.length >= 15 && ![stamps containsObject:[n substringToIndex:15]]) [stamps addObject:[n substringToIndex:15]];
        if (stamps.count < 2) { [self withState:i alert:@{ @"title" : @"No earlier launch yet", @"message" : @"Play once, then come back here to share its log." }]; return; }
        NSString* stamp = stamps[stamps.count - 2];
        NSMutableArray* items = [NSMutableArray array];
        for (NSString* n in names) if ([n hasPrefix:stamp]) [items addObject:[NSURL fileURLWithPath:[self.logsDir stringByAppendingPathComponent:n]]];
        [self share:items reply:i]; return;
    }
    if ([cmd isEqualToString:@"fetch_artwork"] && game) { [self fetchArtwork:game reply:i]; return; }
    [self reply:i ok:NO value:[@"unknown command: " stringByAppendingString:cmd]];
}

- (void)share:(NSArray*)items reply:(NSNumber*)i {
    UIActivityViewController* vc = [[UIActivityViewController alloc] initWithActivityItems:items applicationActivities:nil];
    vc.popoverPresentationController.sourceView = self.view;
    vc.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMidY(self.view.bounds), 1, 1);
    __weak OPWebLauncher* me = self;
    vc.completionWithItemsHandler = ^(UIActivityType, BOOL, NSArray*, NSError*) { [me withState:i alert:nil]; };
    [self presentViewController:vc animated:YES completion:nil];
}

// ---- Document picker ----

- (void)pickFiles:(NSInteger)slot reply:(NSNumber*)i {
    self.importSlot = slot;
    self.pendingId = i;
    UIDocumentPickerViewController* p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeItem ] asCopy:YES];
    p.allowsMultipleSelection = (slot == 0);
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}

- (void)finish:(NSDictionary*)alert {
    NSNumber* i = self.pendingId;
    self.pendingId = nil;
    if (i) [self withState:i alert:alert];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)picker { [self finish:nil]; }

- (void)documentPicker:(UIDocumentPickerViewController*)picker didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    NSFileManager* fm = NSFileManager.defaultManager;
    if (self.importSlot == 0) {
        NSString* cue = nil, *image = nil, *problem = nil;
        for (NSURL* u in urls) {
            NSString* dst = [self.gamesDir stringByAppendingPathComponent:u.lastPathComponent];
            [fm removeItemAtPath:dst error:nil];
            NSError* e = nil;
            if (![fm moveItemAtURL:u toURL:[NSURL fileURLWithPath:dst] error:&e]) { e = nil; [fm copyItemAtURL:u toURL:[NSURL fileURLWithPath:dst] error:&e]; }
            if (e) { problem = e.localizedDescription; continue; }
            NSString* ext = dst.pathExtension.lowercaseString;
            if ([ext isEqualToString:@"cue"]) { if (!cue) cue = dst; }
            else if ([@[ @"bin", @"iso", @"img" ] containsObject:ext]) { if (!image) image = dst; }
        }
        [self.discGame removeAllObjects];   // a cue whose track just arrived reads differently now
        [self reload];
        NSString* pick = cue ?: image;
        NSDictionary* alert = problem ? @{ @"title" : @"Couldn't add that file", @"message" : problem } : nil;
        if (pick && [self.discs containsObject:pick]) {
            NSString* t = self.discGame[pick];
            NSString* tag = t.length ? t : self.games[self.mine][@"tag"];
            NSInteger idx = 0;
            for (NSUInteger k = 0; k < self.games.count; k++) if ([self.games[k][@"tag"] isEqualToString:tag]) idx = (NSInteger)k;
            if (![self plays:idx]) {
                alert = @{ @"title" : @"That disc is another game",
                           @"message" : [NSString stringWithFormat:@"This app plays %@; the disc you added is a game it doesn't have.", self.games[self.mine][@"title"]] };
            } else {
                [self remember:pick tag:tag];
                NSArray* missing = [self missingTracks:pick];
                if (missing.count && !alert)
                    alert = @{ @"title" : @"Add the track file too",
                               @"message" : [NSString stringWithFormat:@"The cue sheet points at %@. Choose “Set up from your disc” again and select it (you can pick the .cue and .bin together).", [missing componentsJoinedByString:@", "]] };
            }
        }
        [self finish:alert];
        return;
    }
    NSURL* u = urls.firstObject;
    NSDictionary* a = [fm attributesOfItemAtPath:u.path error:nil];
    if (a.fileSize != kCardSize) {
        [fm removeItemAtURL:u error:nil];
        [self finish:@{ @"title" : @"That isn't a memory card", @"message" : @"Choose a raw PlayStation memory card file (.mcr, exactly 128 KB), the kind Export makes." }];
        return;
    }
    NSString* dst = [self cardPath:self.importSlot];
    if ([fm fileExistsAtPath:dst]) {
        NSString* backups = [self.savesDir stringByAppendingPathComponent:@"Backups"];
        [fm createDirectoryAtPath:backups withIntermediateDirectories:YES attributes:nil error:nil];
        NSDateFormatter* f = [NSDateFormatter new];
        f.dateFormat = @"yyyyMMdd-HHmmss";
        [fm moveItemAtPath:dst toPath:[backups stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-card%ld.mcr", [f stringFromDate:NSDate.date], (long)self.importSlot]] error:nil];
    }
    NSError* e = nil;
    if (![fm moveItemAtURL:u toURL:[NSURL fileURLWithPath:dst] error:&e]) { e = nil; [fm copyItemAtURL:u toURL:[NSURL fileURLWithPath:dst] error:&e]; }
    [self finish:e ? @{ @"title" : @"Couldn't import the card", @"message" : e.localizedDescription } : nil];
}

// ---- Artwork from SteamGridDB, with the player's own API key ----

- (void)fetchArtwork:(NSDictionary*)g reply:(NSNumber*)i {
    NSString* key = [NSUserDefaults.standardUserDefaults stringForKey:kSGDBKey];
    __weak OPWebLauncher* me = self;
    void (^fail)(NSString*) = ^(NSString* why) {
        dispatch_async(dispatch_get_main_queue(), ^{ [me withState:i alert:@{ @"title" : @"No artwork", @"message" : why }]; });
    };
    if (!key.length) { fail(@"Add a SteamGridDB API key first."); return; }
    NSURLSession* ses = NSURLSession.sharedSession;
    NSURL* (^api)(NSString*) = ^NSURL*(NSString* path) { return [NSURL URLWithString:[@"https://www.steamgriddb.com/api/v2/" stringByAppendingString:path]]; };
    NSMutableURLRequest* q = [NSMutableURLRequest requestWithURL:api([@"search/autocomplete/" stringByAppendingString:
        [g[@"title"] stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.URLPathAllowedCharacterSet]])];
    [q setValue:[@"Bearer " stringByAppendingString:key] forHTTPHeaderField:@"Authorization"];
    [[ses dataTaskWithRequest:q completionHandler:^(NSData* d, NSURLResponse*, NSError* e) {
        NSDictionary* j = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
        NSArray* hits = [j[@"data"] isKindOfClass:NSArray.class] ? j[@"data"] : nil;
        if (!hits.count) { fail(e ? e.localizedDescription : @"SteamGridDB had no match (or the API key was refused)."); return; }
        NSMutableURLRequest* q2 = [NSMutableURLRequest requestWithURL:api([NSString stringWithFormat:@"heroes/game/%@", hits[0][@"id"]])];
        [q2 setValue:[@"Bearer " stringByAppendingString:key] forHTTPHeaderField:@"Authorization"];
        [[ses dataTaskWithRequest:q2 completionHandler:^(NSData* d2, NSURLResponse*, NSError*) {
            NSDictionary* j2 = d2 ? [NSJSONSerialization JSONObjectWithData:d2 options:0 error:nil] : nil;
            NSArray* heroes = [j2[@"data"] isKindOfClass:NSArray.class] ? j2[@"data"] : nil;
            NSURL* u = heroes.count ? [NSURL URLWithString:heroes[0][@"url"]] : nil;
            if (!u) { fail(@"SteamGridDB has no background for this game."); return; }
            [[ses dataTaskWithURL:u completionHandler:^(NSData* img, NSURLResponse*, NSError*) {
                UIImage* ui = img ? [UIImage imageWithData:img] : nil;
                if (!ui) { fail(@"The image did not download."); return; }
                dispatch_async(dispatch_get_main_queue(), ^{
                    NSString* dst = [[me artDir] stringByAppendingPathComponent:[g[@"tag"] stringByAppendingString:@".jpg"]];
                    [UIImageJPEGRepresentation(ui, 0.9) writeToFile:dst atomically:YES];
                    me.artStamp++;
                    [me withState:i alert:nil];
                });
            }] resume];
        }] resume];
    }] resume];
}

// ---- Game controller: relayed to the page as window.__pad("up" ...) ----

- (void)pad:(NSString*)action {
    if (self.presentedViewController && ![action isEqualToString:@"back"]) return;
    if (self.presentedViewController) { [self dismissViewControllerAnimated:YES completion:nil]; return; }
    [self.web evaluateJavaScript:[NSString stringWithFormat:@"window.__pad&&window.__pad(\"%@\")", action] completionHandler:nil];
}

- (void)controllerAppeared {
    for (GCController* pad in GCController.controllers) {
        GCExtendedGamepad* g = pad.extendedGamepad;
        if (!g) continue;
        __weak OPWebLauncher* me = self;
        void (^on)(GCControllerButtonInput*, NSString*) = ^(GCControllerButtonInput* b, NSString* act) {
            b.pressedChangedHandler = ^(GCControllerButtonInput*, float, BOOL p) { if (p) [me pad:act]; };
        };
        on(g.dpad.up, @"up"); on(g.dpad.down, @"down"); on(g.leftThumbstick.up, @"up"); on(g.leftThumbstick.down, @"down");
        on(g.leftShoulder, @"prev"); on(g.rightShoulder, @"nextTab"); on(g.buttonA, @"main"); on(g.buttonX, @"more"); on(g.buttonB, @"back");
    }
}

- (void)releaseControllers {
    for (GCController* pad in GCController.controllers) {
        GCExtendedGamepad* g = pad.extendedGamepad;
        if (!g) continue;
        for (GCControllerButtonInput* b in @[ g.dpad.up, g.dpad.down, g.leftThumbstick.up, g.leftThumbstick.down,
                                              g.leftShoulder, g.rightShoulder, g.buttonA, g.buttonX, g.buttonB ])
            b.pressedChangedHandler = nil;
    }
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [self.web.configuration.userContentController removeScriptMessageHandlerForName:@"openpete"];
}
@end

std::string openpete_ios_launcher_resolution() { return currentResolution().UTF8String; }

std::string openpete_ios_launcher_run(const std::string& games, const std::string& saves, const std::string& logs) {
    @autoreleasepool {
        OPWebLauncher* launcher = [OPWebLauncher new];
        launcher.gamesDir = [NSString stringWithUTF8String:games.c_str()];
        launcher.savesDir = [NSString stringWithUTF8String:saves.c_str()];
        launcher.logsDir = [NSString stringWithUTF8String:logs.c_str()];
        UIWindowScene* scene = nil;
        for (UIScene* candidate in UIApplication.sharedApplication.connectedScenes)
            if ([candidate isKindOfClass:UIWindowScene.class]) { scene = (UIWindowScene*)candidate; break; }
        UIWindow* window = scene ? [[UIWindow alloc] initWithWindowScene:scene] : [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
        window.rootViewController = launcher;
        [window makeKeyAndVisible];
        while (!launcher.done) {
            @autoreleasepool { [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]]; }
        }
        [launcher releaseControllers];
        std::string disc = launcher.chosen.UTF8String;
        window.hidden = YES;
        window.rootViewController = nil;
        return disc;
    }
}
