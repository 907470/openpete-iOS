// games/common/ios_launcher_settings.inc.h - the start screen's pre-launch settings, shared by both
// start screens (included by exactly one .mm: whichever is built). Each is stored in NSUserDefaults and,
// when it is not "" (auto), passed as a flag at boot; a flag beats openpete.toml and the in-game menu's
// saved block, and "" leaves those in charge. Resolution has its own key and is passed by ios_boot.h.
#pragma once
#import <Foundation/Foundation.h>
#include <string>
#include <vector>
#include "ios_launcher.h"

__attribute__((unused)) static NSArray<NSDictionary*>* opSettingDefs(void) {
    static NSArray* defs;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        defs = @[
            @{ @"key" : @"render_fps", @"label" : @"Frame rate", @"flag" : @"--render-fps",
               @"hint" : @"Auto draws in-between pictures up to the screen's refresh rate (120 Hz on a Pro), which is the heaviest. 30 or Original runs coolest.",
               @"choices" : @[ @[ @"", @"Auto" ], @[ @"0", @"Original" ], @[ @"30", @"30" ], @[ @"60", @"60" ] ] },
            @{ @"key" : @"ssaa", @"label" : @"Supersampling", @"flag" : @"--ssaa",
               @"hint" : @"Smoother edges at N×N the work. Keep Off on a phone.",
               @"choices" : @[ @[ @"", @"Auto" ], @[ @"1", @"Off" ], @[ @"2", @"2×" ], @[ @"3", @"3×" ] ] },
            @{ @"key" : @"vsync", @"label" : @"VSync", @"flag" : @"--vsync",
               @"hint" : @"Locks pictures to the display's refresh; Off can run hotter.",
               @"choices" : @[ @[ @"", @"Auto" ], @[ @"1", @"On" ], @[ @"0", @"Off" ] ] },
            @{ @"key" : @"perf_stats", @"label" : @"Frame counter", @"flag" : @"--perf-stats",
               @"hint" : @"The readout in the corner while playing.",
               @"choices" : @[ @[ @"", @"Auto" ], @[ @"off", @"Off" ], @[ @"fps", @"FPS" ], @[ @"detailed", @"Detailed" ] ] },
        ];
    });
    return defs;
}

__attribute__((unused)) static NSString* opSettingKey(NSString* key) { return [@"OpenPeteSetting." stringByAppendingString:key]; }

__attribute__((unused)) static NSString* opSettingValue(NSString* key) {
    return [NSUserDefaults.standardUserDefaults stringForKey:opSettingKey(key)] ?: @"";
}

// Sets a known setting to one of its choices; anything else is ignored. Returns whether it was applied.
__attribute__((unused)) static BOOL opSettingSet(NSString* key, NSString* value) {
    for (NSDictionary* d in opSettingDefs()) {
        if (![d[@"key"] isEqualToString:key]) continue;
        for (NSArray* c in d[@"choices"])
            if ([c[0] isEqualToString:value]) {
                [NSUserDefaults.standardUserDefaults setObject:value forKey:opSettingKey(key)];
                return YES;
            }
    }
    return NO;
}

__attribute__((unused)) static void opSettingsReset(void) {
    for (NSDictionary* d in opSettingDefs())
        [NSUserDefaults.standardUserDefaults removeObjectForKey:opSettingKey(d[@"key"])];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"OpenPeteResolution"];
}

std::vector<std::string> openpete_ios_launcher_extra_args() {
    std::vector<std::string> out;
    // Debug: record Spyro's flying/animation frames and the textures to Documents/SpyroCapture.
    if ([NSUserDefaults.standardUserDefaults boolForKey:@"OpenPeteCaptureSpyro"]) {
        NSString* docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
        NSString* dir = [docs stringByAppendingPathComponent:@"SpyroCapture"];
        [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
        setenv("OPENPETE_SPYRO_CAPTURE", dir.UTF8String, 1);
    }
    for (NSDictionary* d in opSettingDefs()) {
        NSString* v = opSettingValue(d[@"key"]);
        if (!v.length) continue;
        out.push_back([d[@"flag"] UTF8String]);
        out.push_back(v.UTF8String);
    }
    return out;
}
