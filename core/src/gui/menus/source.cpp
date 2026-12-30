#include <gui/menus/source.h>
#include <gui/menus/source_offset_policy.h>
#include <utility>
#include <imgui.h>
#include <gui/gui.h>
#include <core.h>
#include <gui/main_window.h>
#include <gui/style.h>
#include <signal_path/signal_path.h>
#include <utils/optionlist.h>
#include <gui/dialogs/dialog_box.h>
#include <gui/widgets/popup_dialog.h>

namespace sourcemenu {
    int sourceId = 0;
    EventHandler<std::string> sourcesChangedHandler;
    EventHandler<std::string> sourceUnregisterHandler;
    OptionList<std::string, std::string> sources;
    std::string selectedSource;

    int decimId = 0;
    OptionList<int, int> decimations;

    bool iqCorrection = false;
    bool invertIQ = false;

    int offsetId = 0;
    double manualOffset = 0.0;
    std::string selectedOffset;
    double effectiveOffset = 0.0;
    bool offsetModeLocked = false;
    OptionList<std::string, double> offsets;
    std::map<std::string, double> namedOffsets;

    PopupDialog addOffsetDlg;
    char newOffsetName[1024];
    double newOffset = 0.0;

    bool showDelOffsetDialog = false;
    std::string delOffsetName = "";

    // Offset IDs
    enum {
        OFFSET_ID_NONE,
        OFFSET_ID_MANUAL,
        OFFSET_ID_CUSTOM_BASE
    };

    void setOffsetModeLocked(bool locked) {
        const bool needsNormalization = locked &&
            (!offsetModeLocked || offsetId != OFFSET_ID_NONE ||
             selectedOffset != "None" || effectiveOffset != 0.0);
        offsetModeLocked = locked;
        if (!needsNormalization) { return; }

        // Direct RTL2832U sampling receives the selected HF frequency directly.
        // Clear both the live mapping and the persisted converter preset so a
        // disconnected upconverter cannot leave a stale IF translation behind.
        offsetId = OFFSET_ID_NONE;
        selectedOffset = "None";
        effectiveOffset = 0.0;
        sigpath::sourceManager.setTuningOffset(0.0);

        core::configManager.acquire();
        auto& conf = core::configManager.conf;
        const bool changed = !conf.contains("selectedOffset") ||
            !conf["selectedOffset"].is_string() || conf["selectedOffset"] != "None";
        conf["selectedOffset"] = "None";
        core::configManager.release(changed);
    }

    void updateOffset() {
        // Compute the effective offset
        switch (offsetId) {
        case OFFSET_ID_NONE:
            effectiveOffset = 0;
            break;
        case OFFSET_ID_MANUAL:
            effectiveOffset = manualOffset;
            break;
        default:
            effectiveOffset = namedOffsets[offsets.name(offsetId)];
            break;
        }

        // Apply it
        sigpath::sourceManager.setTuningOffset(effectiveOffset);
    }

    void selectOffsetById(int id) {
        // Direct sampling has no external frequency converter; do not allow a
        // saved or manually selected converter offset to shift the HF dial.
        if (offsetModeLocked) { id = OFFSET_ID_NONE; }

        // Update the offset mode
        offsetId = id;
        selectedOffset = offsets.name(id);

        // Update the offset
        updateOffset();
    }

    void selectOffsetByName(const std::string& name) {
        // If the name doesn't exist, select 'None'
        if (!offsets.nameExists(name)) {
            selectOffsetById(OFFSET_ID_NONE);
            return;
        }

        // Select using the ID associated with the name
        selectOffsetById(offsets.nameId(name));
    }

    void refreshSources() {
        // Get sources
        auto sourceNames = sigpath::sourceManager.getSourceNames();

        // Define source options
        sources.clear();
        for (auto name : sourceNames) {
            sources.define(name, name, name);
        }
    }

    void selectSource(std::string name) {
        // If there is no source, give up
        if (sources.empty()) {
            sourceId = 0;
            selectedSource.clear();
            return;
        }

        // If a source with the given name doesn't exist, select the first source instead
        if (!sources.valueExists(name)) {
            selectSource(sources.value(0));
            return;
        }

        // Update the GUI variables
        sourceId = sources.valueId(name);
        selectedSource = name;

        // Select the source module
        sigpath::sourceManager.selectSource(name);
    }

    void onSourcesChanged(std::string name, void* ctx) {
        // Update the source list
        refreshSources();

        // Reselect the current source
        selectSource(selectedSource);
    }

    void onSourceUnregister(std::string name, void* ctx) {
        if (name != selectedSource) { return; }

        // TODO: Stop everything
    }

    void reloadOffsets() {
        // Clear list
        offsets.clear();
        namedOffsets.clear();

        // Define special offset modes
        offsets.define("None", OFFSET_ID_NONE);
        offsets.define("Manual", OFFSET_ID_MANUAL);

        // Acquire the config file
        core::configManager.acquire();
        auto& conf = core::configManager.conf;
        auto& offsetConfig = conf["offsets"];
        bool configChanged = false;

        // Keep the converter presets available and migrate their legacy labels.
        // In SDR++ an upconverter's positive IF shift is added to the dial frequency.
        const std::pair<const char*, const char*> legacyNames[] = {
            { "Spyverter", "SpyVerter R2" },
            { "SpyVerter", "SpyVerter R2" },
            { "Ham-It-Up", "Nooelec Ham-It-Up" }
        };

        for (const auto& [legacyName, currentName] : legacyNames) {
            if (offsetConfig.contains(legacyName)) {
                offsetConfig.erase(legacyName);
                configChanged = true;
            }
            const std::string selected = conf.value("selectedOffset", std::string());
            if (selected == legacyName) {
                conf["selectedOffset"] = currentName;
                configChanged = true;
            }
        }

        for (const auto& [name, offset] : CONVERTER_OFFSET_PRESETS) {
            if (!offsetConfig.contains(name) || !offsetConfig[name].is_number()
                || offsetConfig[name].get<double>() != offset) {
                offsetConfig[name] = offset;
                configChanged = true;
            }
        }

        // Load custom offsets
        auto ofs = offsetConfig.items();
        for (auto& o : ofs) {
            namedOffsets[o.key()] = (double)o.value();
        }

        // Define custom offsets
        for (auto& [name, offset] : namedOffsets) {
            offsets.define(name, offsets.size());
        }

        // Persist preset creation, value corrections, and legacy-name migration.
        core::configManager.release(configChanged);
    }

    void init() {
        // Load offset modes
        reloadOffsets();

        // Define decimation values
        decimations.define(1, "None", 1);
        decimations.define(2, "2x", 2);
        decimations.define(4, "4x", 4);
        decimations.define(8, "8x", 8);
        decimations.define(16, "16x", 16);
        decimations.define(32, "32x", 32);
        decimations.define(64, "64x", 64);

        // Acquire the config file
        core::configManager.acquire();

        // Load other settings
        std::string selectedSource = core::configManager.conf["source"];
        manualOffset = core::configManager.conf["manualOffset"];
        std::string selectedOffset = core::configManager.conf["selectedOffset"];
        iqCorrection = core::configManager.conf["iqCorrection"];
        invertIQ = core::configManager.conf["invertIQ"];
        int decimation = core::configManager.conf["decimation"];
        if (decimations.keyExists(decimation)) {
            decimId = decimations.keyId(decimation);
        }

        // Release the config file
        core::configManager.release();

        // Select the source module
        refreshSources();
        selectSource(selectedSource);

        // Update frontend settings
        sigpath::iqFrontEnd.setDCBlocking(iqCorrection);
        sigpath::iqFrontEnd.setInvertIQ(invertIQ);
        sigpath::iqFrontEnd.setDecimation(decimations.value(decimId));
        selectOffsetByName(selectedOffset);

        // Register handlers
        sourcesChangedHandler.handler = onSourcesChanged;
        sourceUnregisterHandler.handler = onSourceUnregister;
        sigpath::sourceManager.onSourceRegistered.bindHandler(&sourcesChangedHandler);
        sigpath::sourceManager.onSourceUnregister.bindHandler(&sourceUnregisterHandler);
        sigpath::sourceManager.onSourceUnregistered.bindHandler(&sourcesChangedHandler);
    }

    void end() {
        // Module teardown must not select another device/rebuild the frontend
        // for every source removed after the render loop has finished.
        sigpath::sourceManager.onSourceRegistered.unbindHandler(&sourcesChangedHandler);
        sigpath::sourceManager.onSourceUnregister.unbindHandler(&sourceUnregisterHandler);
        sigpath::sourceManager.onSourceUnregistered.unbindHandler(&sourcesChangedHandler);
    }

    void addOffset(const std::string& name, double offset) {
        // Acquire the config file
        core::configManager.acquire();

        // Define a new offset
        core::configManager.conf["offsets"][name] = offset;

        // Acquire the config file
        core::configManager.release(true);

        // Reload the offsets
        reloadOffsets();

        // Attempt to re-select the same one
        selectOffsetByName(selectedOffset);
    }

    void delOffset(const std::string& name) {
        // Acquire the config file
        core::configManager.acquire();

        // Define a new offset
        core::configManager.conf["offsets"].erase(name);

        // Acquire the config file
        core::configManager.release(true);

        // Reload the offsets
        reloadOffsets();

        // Attempt to re-select the same one
        selectOffsetByName(selectedOffset);
    }

    void addOffsetDialog() {
        gui::mainWindow.lockWaterfallControls = true;

        const char* id = "Add offset##sdrpp_add_offset_dialog_";
        if (addOffsetDlg.begin(id, ImGuiWindowFlags_NoResize)) {
            ImGui::LeftLabelFill("Name");
            ImGui::InputText("##sdrpp_add_offset_name", newOffsetName, 1023);

            ImGui::LeftLabelFill("Offset");
            ImGui::InputDouble("##sdrpp_add_offset_offset", &newOffset);

            bool nameExists = offsets.nameExists(newOffsetName);
            bool reservedName = !strcmp(newOffsetName, "None") || !strcmp(newOffsetName, "Manual");
            bool denyApply = !newOffsetName[0] || nameExists || reservedName;

            if (nameExists) {
                ImGui::TextColored(ImVec4(1.0f, 0.0f, 0.0f, 1.0f), "An offset with the given name already exists.");
            }
            else if (reservedName) {
                ImGui::TextColored(ImVec4(1.0f, 0.0f, 0.0f, 1.0f), "The given name is reserved.");
            }

            if (addOffsetDlg.applyButton("Apply", denyApply)) {
                addOffset(newOffsetName, newOffset);
                addOffsetDlg.close();
            }
            ImGui::SameLine();
            if (addOffsetDlg.cancelButton()) {
                addOffsetDlg.close();
            }
            addOffsetDlg.end();
        }
    }

    void draw(void* ctx) {
        float itemWidth = ImGui::GetContentRegionAvail().x;
        float lineHeight = ImGui::GetTextLineHeightWithSpacing();
        float spacing = lineHeight - ImGui::GetTextLineHeight();
        bool running = gui::mainWindow.sdrIsRunning();

        if (running) { style::beginDisabled(); }

        ImGui::SetNextItemWidth(itemWidth);
        if (ImGui::Combo("##source", &sourceId, sources.txt)) {
            std::string newSource = sources.value(sourceId);
            selectSource(newSource);
            core::configManager.acquire();
            core::configManager.conf["source"] = newSource;
            core::configManager.release(true);
        }

        if (running) { style::endDisabled(); }

        sigpath::sourceManager.showSelectedMenu();

        if (ImGui::Checkbox("IQ Correction##_sdrpp_iq_corr", &iqCorrection)) {
            sigpath::iqFrontEnd.setDCBlocking(iqCorrection);
            core::configManager.acquire();
            core::configManager.conf["iqCorrection"] = iqCorrection;
            core::configManager.release(true);
        }

        if (ImGui::Checkbox("Invert IQ##_sdrpp_inv_iq", &invertIQ)) {
            sigpath::iqFrontEnd.setInvertIQ(invertIQ);
            core::configManager.acquire();
            core::configManager.conf["invertIQ"] = invertIQ;
            core::configManager.release(true);
        }

        ImGui::LeftLabel("Offset mode");
        ImGui::SetNextItemWidth(itemWidth - ImGui::GetCursorPosX() - 2.0f*(lineHeight + 1.5f*spacing));
        if (offsetModeLocked) { ImGui::BeginDisabled(); }
        if (ImGui::Combo("##_sdrpp_offset", &offsetId, offsets.txt)) {
            selectOffsetById(offsetId);
            core::configManager.acquire();
            core::configManager.conf["selectedOffset"] = offsets.key(offsetId);
            core::configManager.release(true);
        }
        if (offsetModeLocked) {
            ImGui::EndDisabled();
            ImGui::TextDisabled("Converter offset is disabled during RTL-SDR Direct Sampling.");
        }
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - spacing);
        if (offsetId < OFFSET_ID_CUSTOM_BASE) { ImGui::BeginDisabled(); }
        if (ImGui::Button("-##_sdrpp_offset_del_", ImVec2(lineHeight + 0.5f*spacing, 0))) {
            delOffsetName = selectedOffset;
            showDelOffsetDialog = true;
        }
        if (offsetId < OFFSET_ID_CUSTOM_BASE) { ImGui::EndDisabled(); }
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - spacing);
        if (ImGui::Button("+##_sdrpp_offset_add_", ImVec2(lineHeight + 0.5f*spacing, 0))) {
            strcpy(newOffsetName, "New Offset");
            addOffsetDlg.request();
        }

        // Offset delete confirmation
        if (ImGui::GenericDialog("sdrpp_del_offset_confirm", showDelOffsetDialog, GENERIC_DIALOG_BUTTONS_YES_NO, []() {
            ImGui::Text("Deleting offset named \"%s\". Are you sure?", delOffsetName.c_str());
        }) == GENERIC_DIALOG_BUTTON_YES) {
            delOffset(delOffsetName);
        }

        // Offset add diaglog
        if (addOffsetDlg.isOpen()) { addOffsetDialog(); }

        if (offsetId != OFFSET_ID_NONE) {
            ImGui::LeftLabel("Offset");
            ImGui::FillWidth();
            if (offsetId == OFFSET_ID_MANUAL) {
                if (ImGui::InputDouble("##freq_offset", &manualOffset, 1.0, 100.0)) {
                    updateOffset();
                    core::configManager.acquire();
                    core::configManager.conf["manualOffset"] = manualOffset;
                    core::configManager.release(true);
                }
            }
            else {
                style::beginDisabled();
                ImGui::InputDouble("##freq_offset", &effectiveOffset, 1.0, 100.0);
                style::endDisabled();
            }
        }

        if (sigpath::sourceManager.selectedSourceSupportsPostDecimation()) {
            if (running) { style::beginDisabled(); }
            ImGui::LeftLabel("Decimation");
            ImGui::FillWidth();
            if (ImGui::Combo("##source_decim", &decimId, decimations.txt)) {
                sigpath::iqFrontEnd.setDecimation(decimations.value(decimId));
                core::configManager.acquire();
                core::configManager.conf["decimation"] = decimations.key(decimId);
                core::configManager.release(true);
            }
            if (running) { style::endDisabled(); }
        }
    }
}
