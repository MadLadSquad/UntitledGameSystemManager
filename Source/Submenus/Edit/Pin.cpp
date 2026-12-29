#include "Pin.hpp"
#include "Instance.hpp"

UntitledGameSystemManager::Pin::Pin() noexcept
{
    state = UIMGUI_COMPONENT_STATE_PAUSED;
}

void UntitledGameSystemManager::Pin::begin() noexcept
{
    beginAutohandle();

}

void UntitledGameSystemManager::Pin::tick(const float deltaTime) noexcept
{
    tickAutohandle(deltaTime);
    auto* inst = static_cast<Instance*>(UImGui::Instance::getGlobal());
    if (inst->selectedContainer != nullptr)
    {
        if (!ImGui::IsPopupOpen("Pin"))
            ImGui::OpenPopup("Pin");
        if (ImGui::BeginPopupModal("Pin", static_cast<bool*>(nullptr)))
        {
            static UImGui::FString cmd;

            ImGui::TextWrapped("This menu creates a new application pin that will be displayed in the game manager!");

            ImGui::Text("Command");
            ImGui::SameLine();
            ImGui::InputText("##command-in", &cmd);

            if (ImGui::Button("Create"))
            {
                // The pin only joins the list on screen once it is actually in the file, so that the two don't
                // disagree when the container has no entry to write it to
                const bool bWritten = inst->editContainerPins(inst->selectedContainer->name, [](ryml::NodeRef pins) -> void
                {
                    pins.append_child().save(cmd);
                });

                if (bWritten)
                    inst->selectedContainer->pins.push_back({ cmd, false });

                cmd.clear();
                state = UIMGUI_COMPONENT_STATE_PAUSED;
            }
            ImGui::SameLine();
            if (ImGui::Button("Close##info"))
                state = UIMGUI_COMPONENT_STATE_PAUSED;
            ImGui::EndPopup();
        }
    }
}

void UntitledGameSystemManager::Pin::end() noexcept
{
    endAutohandle();

}