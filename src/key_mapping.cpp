#include "key_mapping.h"
#include "config_store.h"   // configGet(), AppConfig, MappingEntry

KeyAction mappingResolve(uint8_t keycode, uint8_t modifier) {
    const AppConfig& cfg = configGet();
    for (int i = 0; i < cfg.mappingCount; i++) {
        const MappingEntry& e = cfg.mapping[i];
        if (e.keycode != keycode || e.modifier != modifier) continue;

        KeyAction a;
        a.found   = true;
        a.mode    = e.mode;
        a.command = e.command;
        a.axis    = e.axis;
        a.dir     = e.dir;
        a.step    = e.step;
        a.feed    = e.feed;
        return a;
    }
    return {};   // found = false
}
