#pragma once
#include "Framework.hpp"
#include "Generated/Config.hpp"
#include <atomic>

namespace UntitledGameSystemManager
{
    class UIMGUI_PUBLIC_API GenericErrorPopup final : public UImGui::WindowComponent
    {
    public:
        GenericErrorPopup() noexcept;
        virtual void begin() noexcept override;
        virtual void tick(float deltaTime) noexcept override;
        virtual void end() noexcept override;
        virtual ~GenericErrorPopup() noexcept override = default;

        // Written by worker threads under the global mutex, so every read has to take it as well
        UImGui::FString popupName;
        UImGui::FString popupString;

        // Raised by a worker once the text above is filled in. Instance::tick turns it into the component state
        // change that actually opens the popup, on the UI thread.
        std::atomic<bool> bPending = false;
    private:

    };
}
