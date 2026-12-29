#include "Poweron.hpp"
#include "Instance.hpp"

UntitledGameSystemManager::Poweron::Poweron() noexcept
{
    state = UIMGUI_COMPONENT_STATE_PAUSED;
}

void UntitledGameSystemManager::Poweron::begin() noexcept
{
    beginAutohandle();

}

void UntitledGameSystemManager::Poweron::tick(const float deltaTime) noexcept
{
    tickAutohandle(deltaTime);

    // The worker cannot close the dialog itself, so the flag it raised is consumed here, on the UI thread. This
    // runs before the selection check below because the selection may have been cleared while the worker ran.
    if (bWorkerFinished.exchange(false))
        state = UIMGUI_COMPONENT_STATE_PAUSED;

    auto* inst = static_cast<Instance*>(UImGui::Instance::getGlobal());
    if (inst->selectedContainer != nullptr)
    {
        if (!ImGui::IsPopupOpen("Power on"))
            ImGui::OpenPopup("Power on");
        if (ImGui::BeginPopupModal("Power on", static_cast<bool*>(nullptr)))
        {
            ImGui::TextWrapped("This action will force the current container to power on! This CANNOT be reversed!");

            if (!inst->bWorkerActive && ImGui::Button("Power on##button"))
            {
                INCUS_RUN_AND_CLOSE(IncusStartContainer, "power on");
            }
            ImGui::SameLine();
            if (!inst->bWorkerActive && ImGui::Button("Close##info"))
                state = UIMGUI_COMPONENT_STATE_PAUSED;
            ImGui::EndPopup();
        }
    }
}

void UntitledGameSystemManager::Poweron::end() noexcept
{
    endAutohandle();

}