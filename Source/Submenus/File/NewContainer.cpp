#include "NewContainer.hpp"
#include "Instance.hpp"

UntitledGameSystemManager::NewContainer::NewContainer() noexcept
{
    state = UIMGUI_COMPONENT_STATE_PAUSED;
}

void UntitledGameSystemManager::NewContainer::begin() noexcept
{
    beginAutohandle();

}

void UntitledGameSystemManager::NewContainer::tick(const float deltaTime)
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

    if (!ImGui::IsPopupOpen("New container"))
        ImGui::OpenPopup("New container");
    if (ImGui::BeginPopupModal("New container", static_cast<bool*>(nullptr)))
    {
        static UImGui::FString name;

        if (bStartExecuting)
        {
            // Written by the worker thread
            UImGui::FString step;
            LOCK(step = currentEvent)

            ImGui::TextWrapped("Started creating a new container. Output is written to the terminal.");
            ImGui::TextWrapped("Current step: %s", step.c_str());
        }
        else
        {
            ImGui::Text("Container name: ");
            ImGui::SameLine();
            ImGui::InputText("##containernameinputbox", &name);
        }

        if (!inst->bWorkerActive && !bStartExecuting && !name.empty())
        {
            if (ImGui::Button("New container##button"))
            {
                // Everything the worker needs is copied here, on the UI thread. "name" in particular is owned by
                // the input box above and keeps changing under the worker's feet while it runs. The renderer
                // getters are UI-thread only as well.
                const UImGui::FString selectedName = name;
                const UImGui::FString scriptPath = inst->configDir + "scripts/ugm-cli-install.sh";
                const DriverInfo driver = getDriverInfo();

                // The installation runs for more than twenty minutes before it reaches the driver step, so it
                // isn't started at all when the version that the NVIDIA packages are selected by is unknown
                if (driver.type == "N" && driver.version.empty())
                {
                    LOCK(
                        inst->genericErrorPopup.popupName = "Couldn't determine the NVIDIA driver version";
                        inst->genericErrorPopup.popupString = "The container installs the NVIDIA driver that "
                            "matches the host's, but the host's driver version couldn't be read from the "
                            "renderer. Reported version: \"" + UImGui::Renderer::getDriverVersion() + "\"";
                    )
                    inst->genericErrorPopup.bPending.store(true);
                    ImGui::EndPopup();
                    return;
                }

                bStartExecuting = true;
                LOCK(currentEvent = "Creating a new container!")

                inst->bWorkerActive.store(true);
                inst->worker = std::thread([this, inst, selectedName, scriptPath, driver]() -> void
                {
                    UImGui::FString localName = selectedName;
                    UImGui::FString dir = scriptPath;

                    INCUS_RUN_STEP(IncusNewContainer, localName.data(), "create", (char*)"archlinux");

                    LOCK(currentEvent = "Uploading installation script to container!")
                    INCUS_RUN_STEP(IncusPushFile, localName.data(), "copy file", (char*)"/root/ugm-cli-install.sh", dir.data());

                    LOCK(currentEvent = "Checking for network connection!")
                    INCUS_RUN_STEP(IncusExec, localName.data(), "check for network connection in", (char*)"bash{{b}}-c{{b}}ping -c 5 google.com || ping -c 5 google.com", true);

                    LOCK(currentEvent = "Restarting container!")
                    INCUS_RUN_STEP(IncusRestartContainer, localName.data(), "restart");

                    LOCK(currentEvent = "Running installation script, may take more than 20 minutes!")
                    // Both arguments are quoted: the version is validated to be a bare dotted number, but this
                    // string is a shell command line and shouldn't depend on that validation staying strict
                    INCUS_RUN_STEP(IncusExec, localName.data(), "execute installation script", ("bash{{b}}-c{{b}}/root/ugm-cli-install.sh \"" + driver.type + "\" \"" + driver.version + "\"").data(), true);

                    LOCK(currentEvent = "Restarting container, finalising installation!")
                    INCUS_RUN_STEP(IncusRestartContainer, localName.data(), "restart");

                    // Reached only when every step above succeeded. Recording the container unconditionally
                    // leaves the config describing containers that were never created.
                    inst->editConfig([&localName](ryml::NodeRef containers) -> void
                    {
                        auto child = containers.append_child();
                        child.set_map();

                        child["container"].save(localName);

                        auto pins = child["pins"];
                        pins.set_seq();
                        pins.append_child().save("steam");
                        pins.append_child().save("lutris");
                        pins.append_child().save("firefox");
                    });

                    // Picking the new container up is the UI thread's job, it owns the container list
                    inst->bReloadConfig.store(true);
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

void UntitledGameSystemManager::NewContainer::end() noexcept
{
    endAutohandle();
}