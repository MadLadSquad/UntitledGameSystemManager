#include "Delete.hpp"
#include "Instance.hpp"

UntitledGameSystemManager::Delete::Delete() noexcept
{
    state = UIMGUI_COMPONENT_STATE_PAUSED;
}

void UntitledGameSystemManager::Delete::begin() noexcept
{
    beginAutohandle();

}

void UntitledGameSystemManager::Delete::tick(const float deltaTime) noexcept
{
    tickAutohandle(deltaTime);

    // The worker cannot close the dialog itself, so the flag it raised is consumed here, on the UI thread. This
    // runs before the selection check below because a successful delete clears the selection.
    if (bWorkerFinished.exchange(false))
        state = UIMGUI_COMPONENT_STATE_PAUSED;

    auto* inst = static_cast<Instance*>(UImGui::Instance::getGlobal());
    if (inst->selectedContainer != nullptr)
    {
        if (!ImGui::IsPopupOpen("Delete"))
            ImGui::OpenPopup("Delete");
        if (ImGui::BeginPopupModal("Delete", static_cast<bool*>(nullptr)))
        {
            ImGui::TextWrapped("This action WILL DELETE the currently selected container! This CANNOT be undone!");

            if (!inst->bWorkerActive && ImGui::Button("Delete##button"))
            {
                // Copied on the UI thread: selectedContainer belongs to it and may be repointed or nulled while
                // the worker runs
                const UImGui::FString selectedName = inst->selectedContainer->name;

                inst->bWorkerActive.store(true);
                inst->worker = std::thread([inst, this, selectedName]() -> void
                {
                    UImGui::FString name = selectedName;

                    // Leave the config alone if the container itself couldn't be deleted, otherwise the entry
                    // disappears from the list while the container is still there
                    if (!INCUS_RUN(IncusDeleteContainer, name.data(), "delete"))
                    {
                        WORKER_FINISH();
                        return;
                    }

                    inst->editConfig([&name](ryml::NodeRef containers) -> void
                    {
                        auto entry = findContainerEntry(containers, name);
                        if (keyValid(entry))
                            containers.remove_child(entry);
                    });

                    // Rebuilding the container list here would invalidate the iterators the renderer is holding,
                    // so the UI thread is asked to do it once this worker has been joined
                    inst->bReloadConfig.store(true);
                    WORKER_FINISH();
                });
            }
            ImGui::SameLine();
            if (!inst->bWorkerActive && ImGui::Button("Close##info"))
                state = UIMGUI_COMPONENT_STATE_PAUSED;
            ImGui::EndPopup();
        }
    }
}

void UntitledGameSystemManager::Delete::end() noexcept
{
    endAutohandle();

}