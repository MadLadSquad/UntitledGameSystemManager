#pragma once
#include <Framework.hpp>
#include <atomic>

namespace UntitledGameSystemManager
{
    class UIMGUI_PUBLIC_API NewContainer final : public UImGui::WindowComponent
    {
    public:
        NewContainer() noexcept;
        virtual void begin() noexcept override;
        virtual void tick(float deltaTime) override;
        virtual void end() noexcept override;
        virtual ~NewContainer() noexcept override = default;
    private:
        // Raised by the worker once it is done. The UI thread closes the dialog on the next frame, because the
        // component state is what the renderer reads to decide whether to tick this component.
        std::atomic<bool> bWorkerFinished = false;

        // Only touched by the UI thread
        bool bStartExecuting = false;

        // Written by the worker as it progresses, read by the UI thread, so both sides take the global mutex
        UImGui::FString currentEvent;
    };
}

