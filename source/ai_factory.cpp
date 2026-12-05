#include "ai_factory.h"

#include <iostream>

std::unique_ptr<ai_root> make_ai_system(const std::string& backend)
{
    if (backend != "ollama" && backend != "gemini")
        std::cerr << "[Warning] Unknown ai_backend \"" << backend << "\" in settings.json (expected \"ollama\" or \"gemini\") - using ollama." << std::endl;

    auto chat = std::make_unique<ai_root>();
    chat->use_backend(backend);
    return chat;
}
