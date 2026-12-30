#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>

using namespace geode::prelude;

namespace {
    constexpr const char* SYSTEM_PROMPT =
        "You are a Geometry Dash level object generator. "
        "Output ONLY a valid Geometry Dash object string in the format: "
        "1,<objectID>,2,<x>,3,<y>;1,<objectID>,2,<x>,3,<y>;... "
        "Common IDs: 1 = standard block, 8 = spike, 39 = small spike, 13 = portal/pad, 35 = yellow pad, 36 = yellow orb. "
        "Grid unit is 30 pixels (1 block = 30). Ground is at y=15. "
        "Do NOT include markdown, backticks, explanations, or newlines. Output ONLY the object string.";

    std::string cleanObjectString(std::string s) {
        // Strip markdown code fences or whitespace if the model added any
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '`')) {
            s.pop_back();
        }
        size_t start = s.find_first_not_of(" \n\r\t`");
        if (start == std::string::npos) return "";
        return s.substr(start);
    }
}

class AIChatPopup : public geode::Popup<EditorUI*> {
protected:
    EditorUI* m_editorUI = nullptr;
    TextInput* m_input = nullptr;
    CCLabelBMFont* m_statusLabel = nullptr;
    CCMenuItemSpriteExtra* m_sendBtn = nullptr;
    EventListener<web::WebTask> m_listener;

    bool setup(EditorUI* editorUI) override {
        m_editorUI = editorUI;
        this->setTitle("AI Level Builder");

        auto winSize = m_mainLayer->getContentSize();

        m_input = TextInput::create(winSize.width - 40.f, "Describe what to build (e.g. 3 spikes)...", "bigFont.fnt");
        m_input->setPosition({winSize.width / 2.f, winSize.height / 2.f + 18.f});
        m_input->setMaxCharCount(300);
        m_mainLayer->addChild(m_input);

        m_statusLabel = CCLabelBMFont::create("Ready.", "chatFont.fnt");
        m_statusLabel->setScale(0.65f);
        m_statusLabel->setPosition({winSize.width / 2.f, winSize.height / 2.f - 20.f});
        m_mainLayer->addChild(m_statusLabel);

        auto sendSpr = ButtonSprite::create("Build", "goldFont.fnt", "GJ_button_01.png", 0.8f);
        m_sendBtn = CCMenuItemSpriteExtra::create(sendSpr, this, menu_selector(AIChatPopup::onSend));
        m_sendBtn->setPosition({winSize.width / 2.f, 32.f});
        m_buttonMenu->addChild(m_sendBtn);

        return true;
    }

    void onSend(CCObject*) {
        auto prompt = m_input->getString();
        if (prompt.empty()) {
            m_statusLabel->setString("Please enter a prompt.");
            return;
        }

        auto apiKey = Mod::get()->getSettingValue<std::string>("api-key");
        if (apiKey.empty()) {
            m_statusLabel->setString("Set your Gemini API Key in Mod Settings!");
            return;
        }

        auto model = Mod::get()->getSettingValue<std::string>("model");
        if (model.empty()) model = "gemini-2.5-flash";

        m_statusLabel->setString("Generating...");
        m_sendBtn->setEnabled(false);

        std::string url = fmt::format(
            "https://generativelanguage.googleapis.com/v1beta/models/{}:generateContent?key={}",
            model, apiKey
        );

        matjson::Value body = matjson::makeObject({
            {"systemInstruction", matjson::makeObject({
                {"parts", matjson::makeArray({
                    matjson::makeObject({{"text", SYSTEM_PROMPT}})
                })}
            })},
            {"contents", matjson::makeArray({
                matjson::makeObject({
                    {"parts", matjson::makeArray({
                        matjson::makeObject({{"text", prompt}})
                    })}
                })
            })}
        });

        auto req = web::WebRequest();
        req.header("Content-Type", "application/json");
        req.bodyJSON(body);

        m_listener.bind([this](web::WebTask::Event* e) {
            if (auto* res = e->getValue()) {
                m_sendBtn->setEnabled(true);
                if (!res->ok()) {
                    m_statusLabel->setString(fmt::format("HTTP Error: {}", res->code()).c_str());
                    return;
                }

                auto jsonRes = res->json();
                if (jsonRes.isErr()) {
                    m_statusLabel->setString("Invalid JSON response.");
                    return;
                }

                auto& root = jsonRes.unwrap();
                auto textOpt = root["candidates"][0]["content"]["parts"][0]["text"].asString();
                if (textOpt.isErr()) {
                    m_statusLabel->setString("No output from AI.");
                    return;
                }

                std::string gdStr = cleanObjectString(textOpt.unwrap());
                if (gdStr.empty() || !m_editorUI || !m_editorUI->m_editorLayer) {
                    m_statusLabel->setString("Empty object string.");
                    return;
                }

                m_editorUI->m_editorLayer->createObjectsFromString(gdStr.c_str(), true, true);
                m_statusLabel->setString("Objects added to level!");
            } else if (e->isCancelled()) {
                m_sendBtn->setEnabled(true);
                m_statusLabel->setString("Request cancelled.");
            }
        });

        m_listener.setFilter(req.post(url));
    }

public:
    static AIChatPopup* create(EditorUI* editorUI) {
        auto ret = new AIChatPopup();
        if (ret && ret->initAnchored(320.f, 180.f, editorUI)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

class $modify(AIEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto spr = ButtonSprite::create("AI", "goldFont.fnt", "GJ_button_04.png", 0.7f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(AIEditorUI::onOpenAI));

        auto menu = CCMenu::create();
        menu->setPosition({winSize.width - 45.f, winSize.height - 90.f});
        menu->addChild(btn);
        menu->setID("ai-builder-menu"_spr);
        this->addChild(menu, 10);

        return true;
    }

    void onOpenAI(CCObject*) {
        AIChatPopup::create(this)->show();
    }
};
