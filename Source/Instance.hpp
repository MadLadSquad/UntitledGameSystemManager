#pragma once
#include <Framework.hpp>
#include <Generated/Config.hpp>
#include "MainView/Widgets.hpp"
#include "Submenus/Widgets.hpp"
#include <atomic>
#include <thread>
#include <Mutex.hpp>
#include "IncusBindings/libUGM_Incus_InternalFuncs.h"

// Runs a sequence of statements while holding the global mutex. The lock is scoped so that an early return or
// an exception thrown inside the block cannot leave the mutex held for the rest of the process' lifetime.
#define LOCK(...)                               \
    {                                           \
        const std::scoped_lock lock{ mutex };   \
        __VA_ARGS__;                            \
    }

// Calls an Incus binding and, on failure, queues the generic error popup with the message the bindings stored.
// Evaluates to true when the call succeeded. Requires a variable named "inst" pointing at the Instance.
#define INCUS_RUN(x, y, z, ...)                                                             \
    ::UntitledGameSystemManager::incusReportResult(x(y __VA_OPT__(,) __VA_ARGS__), inst,    \
        UImGui::FString("Failed to " z " the following container: ") + y)

// Hands the worker back to the UI thread. Nothing that the renderer reads - the component state, the container
// list - may be written from the worker itself, so finishing is reduced to setting two atomic flags that
// Instance::tick and the dialog's own tick observe on the next frame.
#define WORKER_FINISH()             \
    bWorkerFinished.store(true);    \
    inst->bFinishedExecution.store(true)

// Runs one step of a multi-step worker, aborting the whole worker if that step failed. Without this a failed
// step would only raise a popup while the remaining steps kept running against a container that, for example,
// was never created in the first place.
#define INCUS_RUN_STEP(...)         \
    if (!INCUS_RUN(__VA_ARGS__))    \
    {                               \
        WORKER_FINISH();            \
        return;                     \
    }

// The whole body of the simple one-operation dialogs. The container name is copied on the UI thread, before the
// worker starts: selectedContainer belongs to the UI thread, which may repoint or null it while the worker runs.
#define INCUS_RUN_AND_CLOSE(x, y)                                               \
    do                                                                          \
    {                                                                           \
        const UImGui::FString selectedName = inst->selectedContainer->name;      \
        inst->bWorkerActive.store(true);                                        \
        inst->worker = std::thread([inst, this, selectedName]() -> void         \
        {                                                                       \
            UImGui::FString name = selectedName;                                \
            INCUS_RUN(x, name.data(), y);                                       \
            WORKER_FINISH();                                                    \
        });                                                                     \
    } while (false)


namespace UntitledGameSystemManager
{
    struct Container
    {
        using Pin = std::pair<UImGui::FString, bool>;

        UImGui::FString name;
        UImGui::TVector<Pin> pins;
    };

    class Instance;

    /**
     * @brief The result codes IncusGetState reports.
     *
     * The negative codes mean that the state couldn't be determined, which is deliberately kept apart from the
     * container being stopped: a container that the daemon cannot be asked about is not the same thing as a
     * container that is off, and showing both as "OFF" invited powering on something that isn't there.
     */
    enum ContainerState : char
    {
        UGM_CONTAINER_STATE_MISSING = -2,
        UGM_CONTAINER_STATE_UNKNOWN = -1,
        UGM_CONTAINER_STATE_STOPPED = 0,
        UGM_CONTAINER_STATE_RUNNING = 1,
    };

    /**
     * @brief Reports the result of an Incus binding call, returning true when it succeeded.
     *
     * On failure the message stored by the bindings is read and the generic error popup is queued. The popup is
     * only queued, not opened: its component state is read by the renderer every frame and may therefore only
     * be written by the UI thread.
     */
    bool incusReportResult(char result, Instance* inst, const UImGui::FString& message) noexcept;

    /**
     * @brief The GPU driver description the container scripts are parameterised with.
     *
     * @var type - "N" when the NVIDIA proprietary driver is in use, "M" for Mesa
     * @var version - the bare driver version, e.g. "610.57.04". Empty when it couldn't be determined, which only
     * matters for "N": the Mesa packages come from the distribution repositories and carry no version.
     */
    struct DriverInfo
    {
        UImGui::FString type;
        UImGui::FString version;
    };

    /**
     * @brief Returns the driver description for the current GPU.
     *
     * Reads renderer state, so it belongs to the UI thread; workers get a copy of the result instead.
     */
    DriverInfo getDriverInfo() noexcept;

    /**
     * @brief Returns the entry of the config's "containers" sequence that describes the container named @p name.
     *
     * Entries that don't carry both a "container" and a "pins" sequence aren't ones this application wrote and
     * are skipped rather than matched, so a returned entry is always safe to read both keys out of. The result
     * is an invalid node when nothing matched - test it with keyValid before using it.
     */
    ryml::NodeRef findContainerEntry(ryml::NodeRef containers, const UImGui::FString& name) noexcept;

    class UIMGUI_PUBLIC_API Instance final : public UImGui::Instance
    {
    public:
        Instance() noexcept;
        virtual void begin() noexcept override;
        virtual void tick(float deltaTime) noexcept override;
        virtual void end() noexcept override;
        virtual ~Instance() noexcept override = default;

        virtual void onEventConfigureStyle(ImGuiStyle& style, ImGuiIO& io) noexcept override;

        void loadConfigData();

        // Owned by the UI thread. Workers must not touch either of these: the renderer walks the container list
        // every frame, so mutating it from a worker invalidates the iterators it is holding. A worker that needs
        // the list rebuilt sets bReloadConfig instead.
        UImGui::TVector<Container> containers;
        Container* selectedContainer = nullptr;

        // Set once in the constructor, read-only afterwards, so it is safe to read from a worker.
        UImGui::FString configDir;

        // Whether the connection to the Incus daemon was established. Only touched by the UI thread.
        bool bConnected = false;

        std::thread worker;
        std::atomic<bool> bWorkerActive = false;
        std::atomic<bool> bFinishedExecution = false;
        std::atomic<bool> bReloadConfig = false;

        GenericErrorPopup genericErrorPopup{};

        /**
         * @brief Reads the config file, hands the "containers" sequence to @p callback and writes the result back.
         *
         * This is the only way the config file is edited. Every caller used to open, parse, guard and rewrite it
         * itself, which meant the same four-step dance - and the same chances to forget the lock or one of the
         * shape checks - once per menu action.
         *
         * Returns false when the file didn't hold a "containers" sequence at all; the callback doesn't run and
         * the file is left as it is in that case, so a caller that also keeps the change in memory can tell
         * whether the two still agree.
         *
         * Takes the global lock for the whole read-modify-write, so it must not be called while holding it.
         */
        bool editConfig(const TFunction<void(ryml::NodeRef containers)>& callback);

        /**
         * @brief Hands the "pins" sequence of the container named @p name to @p callback and writes the file back.
         *
         * Returns false when no entry for @p name could be found, in which case the callback never ran.
         * Same locking rule as editConfig, which this is written in terms of.
         */
        bool editContainerPins(const UImGui::FString& name, const TFunction<void(ryml::NodeRef pins)>& callback);
    private:
        ryml::NodeRef loadConfigGeneric(ryml::Tree& tree);
        void outputConfig(ryml::NodeRef node) const noexcept;

        /**
         * @brief Replaces a config file that can't be understood with an empty one.
         *
         * The unreadable file is renamed to "layout.yaml.broken" first, so that a hand-written pin list isn't
         * lost to a typo. @p reason is what gets logged as the cause.
         */
        void resetConfig(const UImGui::FString& reason) const noexcept;

        friend class MainBar;
        friend class MainView;
        friend class SidePanel;

        Pin pin{};
        Poweroff poweroff{};
        Poweron poweron{};
        Restart restart{};
        ScriptGen scriptGen{};
        Update update{};
        Exit exitWidget{};
        NewContainer newContainer{};
        Help help{};
        About about{};
        Delete del{};

        MainBar mainBar{};
        MainView mainView{};
        SidePanel sidePanel{};

        ConnectionPopup connectionPopup{};
    };
}

