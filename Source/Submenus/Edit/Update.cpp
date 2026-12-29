#include "Update.hpp"
#include <Instance.hpp>

UntitledGameSystemManager::Update::Update() noexcept
{
    state = UIMGUI_COMPONENT_STATE_PAUSED;
}

void UntitledGameSystemManager::Update::begin() noexcept
{
    beginAutohandle();

}

void UntitledGameSystemManager::Update::tick(const float deltaTime) noexcept
{
    tickAutohandle(deltaTime);
    auto* inst = static_cast<Instance*>(UImGui::Instance::getGlobal());

    // The worker cannot close the dialog itself, so the flag it raised is consumed here, on the UI thread.
    // Instance::tick owns bFinishedExecution, which is why this dialog no longer looks at it.
    if (bWorkerFinished.exchange(false))
    {
        bStartExecuting = false;
        state = UIMGUI_COMPONENT_STATE_PAUSED;
    }

    if (!ImGui::IsPopupOpen("Update container"))
        ImGui::OpenPopup("Update container");
    if (ImGui::BeginPopupModal("Update container", static_cast<bool*>(nullptr)))
    {
        if (bStartExecuting)
        {
            // Written by the worker thread
            UImGui::FString step;
            LOCK(step = currentEvent)

            ImGui::TextWrapped("Started updating the container!");
            ImGui::TextWrapped("Current step: %s", step.c_str());
        }
        else
            ImGui::Text("This will run the update script on your container. After being started, the window will close automatically once the update finishes.");

        auto* container = inst->selectedContainer;

        if (!inst->bWorkerActive && !bStartExecuting && container != nullptr && !container->name.empty())
        {
            if (ImGui::Button("Update container##button"))
            {
                // Copied on the UI thread. The container pointer itself must not outlive this frame: it points
                // into the container list, which the UI thread rebuilds whenever the config is reloaded.
                const UImGui::FString selectedName = container->name;
                const UImGui::FString scriptPath = inst->configDir + "scripts/ugm-cli-update.sh";
                const DriverInfo driver = getDriverInfo();

                // The update reinstalls the driver to match the host's, so without a version there is nothing
                // sensible for the script to fetch
                if (driver.type == "N" && driver.version.empty())
                {
                    LOCK(
                        inst->genericErrorPopup.popupName = "Couldn't determine the NVIDIA driver version";
                        inst->genericErrorPopup.popupString = "The update installs the NVIDIA driver that "
                            "matches the host's, but the host's driver version couldn't be read from the "
                            "renderer. Reported version: \"" + UImGui::Renderer::getDriverVersion() + "\"";
                    )
                    inst->genericErrorPopup.bPending.store(true);
                    ImGui::EndPopup();
                    return;
                }

                bStartExecuting = true;
                LOCK(currentEvent = "Starting container!")

                inst->bWorkerActive.store(true);
                inst->worker = std::thread([inst, this, selectedName, scriptPath, driver]() -> void
                {
                    UImGui::FString name = selectedName;
                    UImGui::FString dir = scriptPath;

                    INCUS_RUN_STEP(IncusStartContainer, name.data(), "start");

                    LOCK(currentEvent = "Copying update script to container!")
                    INCUS_RUN_STEP(IncusPushFile, name.data(), "copy file", (char*)"/root/ugm-cli-update.sh", dir.data());

                    // The output is left on stdout/stderr, which the bindings wire to the process' own: it used
                    // to be redirected into /root/out.txt inside the container while the dialog claimed it was
                    // going to the terminal, which left a long update looking like it had hung
                    LOCK(currentEvent = "Running the update script(output written to the terminal)!")
                    INCUS_RUN_STEP(IncusExec, name.data(), "execute command", ("bash{{b}}-c{{b}}/root/ugm-cli-update.sh \"" + driver.type + "\" \"" + driver.version + "\"").data(), true);

                    LOCK(currentEvent = "Restarting container, finalising installation!")
                    INCUS_RUN_STEP(IncusRestartContainer, name.data(), "restart");

                    WORKER_FINISH();
                });
            }
            else
                ImGui::SameLine();
        }
        if (!inst->bWorkerActive && !bStartExecuting && ImGui::Button("Close##info"))
            state = UIMGUI_COMPONENT_STATE_PAUSED;
        ImGui::EndPopup();
    }
}

void UntitledGameSystemManager::Update::end() noexcept
{
    endAutohandle();

}