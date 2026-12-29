#include "GenericErrorPopup.hpp"
#include <Mutex.hpp>
#include "Instance.hpp"

UntitledGameSystemManager::GenericErrorPopup::GenericErrorPopup() noexcept
{
    state = UIMGUI_COMPONENT_STATE_PAUSED;
}

void UntitledGameSystemManager::GenericErrorPopup::begin() noexcept
{
    beginAutohandle();

}

void UntitledGameSystemManager::GenericErrorPopup::tick(const float deltaTime) noexcept
{
    tickAutohandle(deltaTime);

    // Both strings are written by worker threads, so they are copied out once under the mutex instead of being
    // read straight out of the members while imgui walks them
    UImGui::FString name;
    UImGui::FString text;
    LOCK(
        name = popupName;
        text = popupString;
    )

    if (!ImGui::IsPopupOpen(name.c_str()))
        ImGui::OpenPopup(name.c_str());
    if (ImGui::BeginPopupModal(name.c_str(), &state))
    {
        ImGui::TextWrapped("%s", text.c_str());

        if (ImGui::Button("Close##Aboutus"))
            state = UIMGUI_COMPONENT_STATE_PAUSED;
        ImGui::EndPopup();
    }
}

void UntitledGameSystemManager::GenericErrorPopup::end() noexcept
{
    endAutohandle();

}