#pragma once

namespace sourcemenu {
    std::string selectedSourceName();
    void selectSource(std::string name);
    void init();
    void end();
    void draw(void* ctx);
}
