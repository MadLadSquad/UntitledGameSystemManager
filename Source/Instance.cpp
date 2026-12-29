#include "Instance.hpp"
#include "IncusBindings/libUGM_Incus_InternalFuncs.h"
#include "Interfaces/RendererInterface.hpp"
#include <csetjmp>
#include <cstdlib>

namespace
{
    // The document a config file is created with, and the one a config file that can't be read is reset to
    constexpr const char* emptyConfig = "containers: []";

    // rapidyaml reports errors by calling its error callback, and its default callback aborts the process: a
    // config file with a stray bracket in it used to take the whole application down before any of the checks
    // written around the parse could run. The callback is required never to return, and the framework is built
    // without exceptions, which leaves jumping back out of the parser as the way to survive a malformed file.
    //
    // Formally, longjmp past frames holding objects with non-trivial destructors is undefined; in practice the
    // parser's arena is leaked and the half-built tree is discarded. That is a bounded, one-off leak on a path
    // that previously killed the process, and the tree is replaced with a freshly parsed empty document.
    thread_local std::jmp_buf yamlErrorJump{};
    thread_local bool bYamlErrorHandlerArmed = false;
    thread_local UImGui::FString yamlErrorMessage{};

    [[noreturn]] void recoverFromYamlError(const ryml::csubstr message)
    {
        if (bYamlErrorHandlerArmed)
        {
            yamlErrorMessage = message.str != nullptr ? UImGui::FString(message.str, message.len) : "unknown error";
            bYamlErrorHandlerArmed = false;
            std::longjmp(yamlErrorJump, 1);
        }

        // Nothing armed a recovery point, so there is nowhere to jump back to and the default behaviour is all
        // that is left
        std::abort();
    }

    [[noreturn]] void onYamlErrorBasic(const ryml::csubstr message, ryml::ErrorDataBasic const&, void*)
    {
        recoverFromYamlError(message);
    }

    [[noreturn]] void onYamlErrorParse(const ryml::csubstr message, ryml::ErrorDataParse const&, void*)
    {
        recoverFromYamlError(message);
    }

    [[noreturn]] void onYamlErrorVisit(const ryml::csubstr message, ryml::ErrorDataVisit const&, void*)
    {
        recoverFromYamlError(message);
    }
}

UntitledGameSystemManager::Instance::Instance() noexcept
{
    initInfo = UImGui::InitInfo
    {
        .titlebarComponents =
        {
            &mainBar
        },
        .windowComponents =
        {
            &mainView,
            &sidePanel,
            &pin,
            &poweroff,
            &poweron,
            &restart,
            &update,
            &exitWidget,
            &newContainer,
            &help,
            &about,
            &del,
            &scriptGen,
            &connectionPopup,
            &genericErrorPopup
        },
        .globalData = static_cast<void*>(this),
        .bGlobalAllocatedOnHeap = false,
        UIMGUI_INIT_INFO_DEFAULT_DIRS,
    };

    // Installed before anything reads a config file, so that a malformed one is recoverable rather than fatal
    ryml::Callbacks callbacks{};
    callbacks.set_error_basic(onYamlErrorBasic);
    callbacks.set_error_parse(onYamlErrorParse);
    callbacks.set_error_visit(onYamlErrorVisit);
    ryml::set_callbacks(callbacks);

    auto configHome = UXDG::XDG_CONFIG_HOME();
    if (configHome.empty())
        configHome = UXDG::HOME() + "/.config";

    configDir += configHome + "/UntitledGameSystemManager/";
    if (!std::filesystem::exists(configDir))
        std::filesystem::create_directories(configDir);

    if (std::filesystem::exists(configDir + "scripts/"))
        std::filesystem::remove_all(configDir + "scripts/");
    std::filesystem::copy(UIMGUI_CONFIG_DIR"Dist", std::filesystem::path(configDir)/"scripts/");

    if (!std::filesystem::exists(configDir + "config/"))
        std::filesystem::create_directory(configDir + "config/");
    if (!std::filesystem::exists(configDir + "config/layout.yaml"))
    {
        std::ofstream outfile((configDir + "config/layout.yaml").c_str());
        outfile << emptyConfig << std::endl;
    }
}

void UntitledGameSystemManager::Instance::begin() noexcept
{
    beginAutohandle();
    loadConfigData();

    // Connect to Incus
    if (IncusCreateConnection() != 0)
    {
        // IncusGetError returns null when the bindings stored no message
        const char* error = IncusGetError();

        connectionPopup.error = error != nullptr ? error : "Unknown error";
        connectionPopup.state = UIMGUI_COMPONENT_STATE_RUNNING;
    }
    else
        bConnected = true;
    IncusRunXHost();
}

void UntitledGameSystemManager::Instance::tick(const float deltaTime) noexcept
{
    tickAutohandle(deltaTime);
    if (bWorkerActive && bFinishedExecution && worker.joinable())
    {
        worker.join();
        bWorkerActive = false;
        bFinishedExecution = false;

        // Reloading rebuilds the container list, which the renderer iterates, so a worker can only request it
        // and the UI thread performs it here, with the worker already joined.
        if (bReloadConfig.exchange(false))
            loadConfigData();
    }

    // Same reasoning for the error popup: workers fill in its text and raise the flag, the UI thread is the
    // only one that may change the component state the renderer reads.
    if (genericErrorPopup.bPending.exchange(false))
        genericErrorPopup.state = UIMGUI_COMPONENT_STATE_RUNNING;
}

UntitledGameSystemManager::DriverInfo UntitledGameSystemManager::getDriverInfo() noexcept
{
    // The vendor name only ever appears in the version string for the NVIDIA proprietary driver. nouveau reports
    // the chipset instead ("NV136") and is served by Mesa like every other open driver, so matching the full
    // vendor name rather than the leading letter of the renderer keeps nouveau out of the proprietary branch.
    static constexpr std::string_view nvidiaMarker = "NVIDIA ";

    const UImGui::FString& gpuName = UImGui::Renderer::getGPUName();
    const UImGui::FString& driverVersion = UImGui::Renderer::getDriverVersion();

    const size_t marker = driverVersion.rfind(nvidiaMarker);
    if (marker == UImGui::FString::npos && !gpuName.starts_with(nvidiaMarker))
        return { .type = "M", .version = {} };

    DriverInfo result{ .type = "N", .version = {} };

    // The OpenGL backend reports GL_VERSION verbatim - "4.6.0 NVIDIA 610.57.04" - but what the scripts need is
    // the trailing driver version on its own: they build an archive.archlinux.org package URL out of it, and the
    // embedded spaces additionally split the shell command line it is interpolated into.
    UImGui::FString version = marker != UImGui::FString::npos
                            ? driverVersion.substr(marker + nvidiaMarker.size())
                            : driverVersion;

    const size_t first = version.find_first_not_of(" \t\r\n");
    const size_t last = version.find_last_not_of(" \t\r\n");
    if (first == UImGui::FString::npos)
        return result;
    version = version.substr(first, last - first + 1);

    // Anything that isn't a bare dotted number can neither name a package nor be safely pasted into a shell
    // command, so it's reported as "couldn't be determined" rather than passed on
    bool bHasDigit = false;
    for (const char character : version)
    {
        if (character >= '0' && character <= '9')
            bHasDigit = true;
        else if (character != '.')
            return result;
    }

    if (bHasDigit)
        result.version = version;
    return result;
}

bool UntitledGameSystemManager::incusReportResult(const char result, Instance* const inst, const UImGui::FString& message) noexcept
{
    if (result == 0)
        return true;

    // The returned string belongs to the bindings and stays valid until the next IncusGetError call
    const char* error = IncusGetError();

    LOCK(
        inst->genericErrorPopup.popupName = message;
        inst->genericErrorPopup.popupString = error != nullptr ? message + " Error: " + error : message;
    )
    inst->genericErrorPopup.bPending.store(true);
    return false;
}

void UntitledGameSystemManager::Instance::end() noexcept
{
    endAutohandle();
    if (worker.joinable())
        worker.join();
    if (connectionPopup.state == UIMGUI_COMPONENT_STATE_PAUSED)
        IncusDestroyConnection();
}

void UntitledGameSystemManager::Instance::onEventConfigureStyle(ImGuiStyle& style, ImGuiIO& io) noexcept
{
}

void UntitledGameSystemManager::Instance::loadConfigData()
{
    containers.clear();
    selectedContainer = nullptr;

    // Held for the read as well as the edits: a worker rewriting the file is a whole-file overwrite, so reading
    // it without the lock can pick up a half-written document
    const std::scoped_lock lock{ mutex };

    ryml::Tree tree;

    auto result = loadConfigGeneric(tree);

    auto cont = result["containers"];
    if (keyValid(cont) && cont.is_seq())
    {
        for (auto a : cont.children())
        {
            auto container = a["container"];
            auto pins = a["pins"];

            if (keyValid(container) && keyValid(pins) && pins.is_seq())
            {
                containers.emplace_back();

                UImGui::TVector<UImGui::FString> data{};
                pins.load(&data);
                for (auto& f : data)
                    containers.back().pins.emplace_back( f, false );

                container.load(&containers.back().name);
            }
            else
            {
                // One malformed entry makes the rest of the list untrustworthy, so the file is reset instead of
                // being read half-way. Whatever was parsed so far is dropped along with it.
                containers.clear();
                resetConfig("one of the entries is missing its \"container\" or \"pins\" key");
                return;
            }
        }
    }
    else
    {
        containers.clear();
        resetConfig("the document doesn't start with a \"containers\" key holding an array of containers");
    }
}

ryml::NodeRef UntitledGameSystemManager::findContainerEntry(ryml::NodeRef containers, const UImGui::FString& name) noexcept
{
    for (auto entry : containers.children())
    {
        auto container = entry["container"];
        auto pins = entry["pins"];

        // Reading a name out of an entry that doesn't have the expected shape would mean reading a node that may
        // not hold one, so those are passed over instead
        if (!keyValid(container) || !keyValid(pins) || !pins.is_seq())
            continue;

        UImGui::FString current{};
        container.load(&current);

        if (current == name)
            return entry;
    }
    return ryml::NodeRef{};
}

bool UntitledGameSystemManager::Instance::editConfig(const TFunction<void(ryml::NodeRef)>& callback)
{
    // The config file is shared between the UI thread and the workers, and both of them read it, edit the tree
    // and write it back. Locking only the write would let one of them base its edit on a document that the other
    // has already replaced, so the lock covers the whole read-modify-write.
    const std::scoped_lock lock{ mutex };

    ryml::Tree tree{};
    auto root = loadConfigGeneric(tree);

    auto containers = root["containers"];
    if (!keyValid(containers) || !containers.is_seq())
        return false;

    // Otherwise the rewritten file comes back out in the flow style the parser recorded
    containers.clear_style();
    callback(containers);

    outputConfig(root);
    return true;
}

bool UntitledGameSystemManager::Instance::editContainerPins(const UImGui::FString& name, const TFunction<void(ryml::NodeRef)>& callback)
{
    bool bFound = false;
    const bool bWritten = editConfig([&name, &callback, &bFound](ryml::NodeRef containers) -> void
    {
        auto entry = findContainerEntry(containers, name);
        if (!keyValid(entry))
            return;

        // findContainerEntry only returns entries whose "pins" key is a sequence, so this needs no further check
        bFound = true;
        callback(entry["pins"]);
    });
    return bWritten && bFound;
}

ryml::NodeRef UntitledGameSystemManager::Instance::loadConfigGeneric(ryml::Tree& tree)
{
    const auto string = UImGui::Utility::loadFileToString(configDir + "config/layout.yaml");
    if (string.empty())
    {
        resetConfig("the file is empty or couldn't be opened");
        tree = ryml::parse_in_arena(ryml::to_csubstr(emptyConfig));
        return tree.rootref();
    }

    // The parser reports a malformed document by calling the error callback installed in the constructor, which
    // jumps back to here rather than aborting. Nothing between this point and the parse may be relied upon
    // afterwards, so the recovery path only touches the tree and the file.
    bYamlErrorHandlerArmed = true;
    if (setjmp(yamlErrorJump) != 0)
    {
        resetConfig("the file isn't valid YAML: " + yamlErrorMessage);
        tree = ryml::parse_in_arena(ryml::to_csubstr(emptyConfig));
        return tree.rootref();
    }

    tree = ryml::parse_in_arena(string.c_str());
    bYamlErrorHandlerArmed = false;

    return tree.rootref();
}

void UntitledGameSystemManager::Instance::resetConfig(const UImGui::FString& reason) const noexcept
{
    const UImGui::FString path = configDir + "config/layout.yaml";

    // The unreadable file is kept rather than overwritten, so a hand-written pin list survives a typo in it.
    // Only the most recent one is worth keeping, which is what rename gives.
    std::error_code code;
    std::filesystem::rename(path, path + ".broken", code);

    const UImGui::FString kept = code
                               ? UImGui::FString("The previous contents couldn't be preserved.")
                               : "The previous contents were kept at: " + path + ".broken";

    Logger::log(R"(The config file couldn't be read and has been reset to an empty one. The file should look
like this, with every member of the "containers" array having a "container" and a "pins" key:

<begin file>
containers:
  - container: steam-arch
    pins:
      - steam
      - lutris
      - firefox
<endfile>
Reason: )", ULOG_LOG_TYPE_ERROR, reason, ". ", kept, " File in question: ", path);

    std::ofstream file(path.c_str());
    file << emptyConfig << std::endl;
}

void UntitledGameSystemManager::Instance::outputConfig(const ryml::NodeRef node) const noexcept
{
    std::ofstream file((configDir + "config/layout.yaml").c_str());
    file << node;
}
