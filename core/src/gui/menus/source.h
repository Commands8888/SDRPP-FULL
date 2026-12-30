#pragma once

namespace sourcemenu {
    void init();
    void end();
    void draw(void* ctx);
    // Lock converter offset selection while an RTL-SDR is using direct sampling.
    void setOffsetModeLocked(bool locked);
}
