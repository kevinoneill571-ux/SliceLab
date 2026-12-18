#pragma once

namespace slicelab
{
    /** Which build this is: "commit, built Mon DD HH:MM" ("+" after the commit: uncommitted changes).
        Shown in the status line when the editor opens. Defined in the generated BuildInfo.cpp. */
    extern const char* const buildStamp;
}
