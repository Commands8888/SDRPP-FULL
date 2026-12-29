#include <gui/menus/bandplan.h>
#include <gui/widgets/bandplan.h>
#include <gui/gui.h>
#include <core.h>
#include <gui/style.h>

namespace bandplanmenu {
    int bandplanId;
    bool bandPlanEnabled;
    int bandPlanPos = 0;

    const char* bandPlanPosTxt = "Bottom\0Top\0";

    // The band plan is a core menu, not a module instance, but this adapter
    // lets the menu widget draw the standard enable checkbox on its header.
    // It is not registered with the module manager, so it persists through
    // the existing "bandPlanEnabled" config key instead of "moduleInstances".
    class BandPlanToggle : public ModuleManager::Instance {
        void postInit() {}
        void enable() { setEnabled(true); }
        void disable() { setEnabled(false); }
        bool isEnabled() { return bandPlanEnabled; }

        void setEnabled(bool en) {
            bandPlanEnabled = en;
            bandPlanEnabled ? gui::waterfall.showBandplan() : gui::waterfall.hideBandplan();
            core::configManager.acquire();
            core::configManager.conf["bandPlanEnabled"] = bandPlanEnabled;
            core::configManager.release(true);
        }
    };
    BandPlanToggle toggle;

    ModuleManager::Instance* getInstance() {
        return &toggle;
    }

    void init() {
        // todo: check if the bandplan wasn't removed
        if (bandplan::bandplanNames.size() == 0) {
            gui::waterfall.hideBandplan();
            return;
        }

        std::string configuredPlan = core::configManager.conf.value("bandPlan", std::string("Geral"));
        auto selectedPlan = bandplan::bandplans.find(configuredPlan);
        if (selectedPlan == bandplan::bandplans.end()) {
            // Migrate the previous "General" default and any unknown selection
            // to the Brazilian plan when it is installed.
            selectedPlan = bandplan::bandplans.find("Geral");
        }
        if (selectedPlan == bandplan::bandplans.end()) {
            selectedPlan = bandplan::bandplans.begin();
        }

        const std::string selectedName = selectedPlan->first;
        bandplanId = std::distance(bandplan::bandplanNames.begin(),
                                   std::find(bandplan::bandplanNames.begin(),
                                             bandplan::bandplanNames.end(), selectedName));
        gui::waterfall.bandplan = &selectedPlan->second;

        if (configuredPlan != selectedName) {
            core::configManager.acquire();
            core::configManager.conf["bandPlan"] = selectedName;
            core::configManager.release(true);
        }

        bandPlanEnabled = core::configManager.conf["bandPlanEnabled"];
        bandPlanEnabled ? gui::waterfall.showBandplan() : gui::waterfall.hideBandplan();
        bandPlanPos = core::configManager.conf["bandPlanPos"];
        gui::waterfall.setBandPlanPos(bandPlanPos);
    }

    void draw(void* ctx) {
        // A missing or empty bandplans directory must not index an empty list.
        if (bandplan::bandplanNames.empty()) {
            ImGui::TextUnformatted("No band plans available.");
            return;
        }
        if (bandplanId < 0 || bandplanId >= (int)bandplan::bandplanNames.size()) {
            bandplanId = 0;
        }
        float menuColumnWidth = ImGui::GetContentRegionAvail().x;
        ImGui::PushItemWidth(menuColumnWidth);
        if (ImGui::Combo("##_bandplan_name_", &bandplanId, bandplan::bandplanNameTxt.c_str())) {
            gui::waterfall.bandplan = &bandplan::bandplans[bandplan::bandplanNames[bandplanId]];
            core::configManager.acquire();
            core::configManager.conf["bandPlan"] = bandplan::bandplanNames[bandplanId];
            core::configManager.release(true);
        }
        ImGui::PopItemWidth();

        ImGui::LeftLabel("Position");
        ImGui::SetNextItemWidth(menuColumnWidth - ImGui::GetCursorPosX());
        if (ImGui::Combo("##_bandplan_pos_", &bandPlanPos, bandPlanPosTxt)) {
            gui::waterfall.setBandPlanPos(bandPlanPos);
            core::configManager.acquire();
            core::configManager.conf["bandPlanPos"] = bandPlanPos;
            core::configManager.release(true);
        }

        bandplan::BandPlan_t plan = bandplan::bandplans[bandplan::bandplanNames[bandplanId]];
        ImGui::Text("Country: %s (%s)", plan.countryName.c_str(), plan.countryCode.c_str());
        ImGui::Text("Author: %s", plan.authorName.c_str());
    }
};
