#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <cctype>

using namespace geode::prelude;

namespace {
    constexpr const char* SYSTEM_PROMPT =
        "You are a Geometry Dash level object generator. "
        "Output ONLY a valid Geometry Dash object string in the format: "
        "1,<objectID>,2,<x>,3,<y>;1,<objectID>,2,<x>,3,<y>;... "
        "Common IDs: 1 = standard block, 8 = spike, 39 = small spike, 35 = yellow pad, 36 = yellow orb. "
        "Grid unit is 30 pixels (1 block = 30). Ground is at y=15. "
        "Do NOT include markdown, backticks, explanations, or newlines. Output ONLY the object string.";

    std::string cleanObjectString(std::string s) {
        auto trim = [](std::string& str) {
            while (!str.empty() && (str.back() == '\n' || str.back() == '\r' || str.back() == ' ' || str.back() == '\t' || str.back() == '`')) {
                str.pop_back();
            }
            size_t start = str.find_first_not_of(" \n\r\t`");
            if (start == std::string::npos) {
                str.clear();
            } else {
                str.erase(0, start);
            }
        };

        trim(s);
        // If the model returned a fenced code block like ```text\n1,1,2,0,3,15;\n```, drop the first line
        if (s.find('\n') != std::string::npos && !std::isdigit(static_cast<unsigned char>(s[0]))) {
            size_t nl = s.find('\n');
            s = s.substr(nl + 1);
            trim(s);
        }
        std::erase(s, '\n');
        std::erase(s, '\r');
        trim(s);
        return s;
    }

    matjson::Value makeTextParts(std::string text) {
        std::vector<matjson::Value> parts;
        parts.push_back(matjson::makeObject({
            {"text", std::move(text)}
        }));
        return matjson::Value(std::move(parts));
    }
}

class AIChatPopup : public geode::Popup {
protected:
    EditorUI* m_editorUI = nullptr;
    TextInput* m_input = nullptr;
    CCLabelBMFont* m_statusLabel = nullptr;
    CCMenuItemSpriteExtra* m_sendBtn = nullptr;
    async::TaskHolder<web::WebResponse> m_listener;

    void setStatus(std::string const& msg) {
        if (!m_statusLabel) return;
        m_statusLabel->setString(msg.c_str());
        m_statusLabel->limitLabelWidth(m_size.width - 36.f, 0.65f, 0.35f);
    }

    bool init(EditorUI* editorUI) {
        if (!Popup::init(340.f, 190.f)) return false;

        m_editorUI = editorUI;
        this->setTitle("AI Level Builder");

        auto size = m_mainLayer->getContentSize();

        m_input = TextInput::create(size.width - 40.f, "Describe what to build (e.g. 3 spikes)...", "chatFont.fnt");
        m_input->setCommonFilter(CommonFilter::None);
        m_input->setPosition({size.width / 2.f, size.height / 2.f + 16.f});
        m_input->setMaxCharCount(500);
        m_mainLayer->addChild(m_input);

        m_statusLabel = CCLabelBMFont::create("Ready.", "chatFont.fnt");
        m_statusLabel->setPosition({size.width / 2.f, size.height / 2.f - 22.f});
        this->setStatus("Ready.");
        m_mainLayer->addChild(m_statusLabel);

        auto sendSpr = ButtonSprite::create("Build", "goldFont.fnt", "GJ_button_01.png", 0.8f);
        m_sendBtn = CCMenuItemSpriteExtra::create(sendSpr, this, menu_selector(AIChatPopup::onSend));
        m_sendBtn->setPosition({size.width / 2.f, 32.f});
        m_buttonMenu->addChild(m_sendBtn);

        return true;
    }

    void onSend(CCObject*) {
        auto prompt = m_input->getString();
        if (prompt.empty()) {
            this->setStatus("Please enter a prompt.");
            return;
        }

        auto apiKey = Mod::get()->getSettingValue<std::string>("api-key");
        if (apiKey.empty()) {
            this->setStatus("Set Claude API Key in Mod Settings!");
            return;
        }

        auto model = Mod::get()->getSettingValue<std::string>("model");
        if (model.empty()) model = "claude-sonnet-4-20250514";

        this->setStatus("Generating...");
        m_sendBtn->setEnabled(false);

        std::string url = "https://api.anthropic.com/v1/messages";

        std::vector<matjson::Value> messages;
        messages.push_back(matjson::makeObject({
            {"role", "user"},
            {"content", prompt}
        }));

        matjson::Value body = matjson::makeObject({
            {"model", model},
            {"max_tokens", 4096},
            {"system", std::string(SYSTEM_PROMPT)},
            {"messages", matjson::Value(std::move(messages))}
        });

        auto req = web::WebRequest();
        req.header("Content-Type", "application/json");
        req.header("x-api-key", apiKey);
        req.header("anthropic-version", "2023-06-01");
        req.bodyJSON(body);

        m_listener.spawn(req.post(url), [this](web::WebResponse res) {
            m_sendBtn->setEnabled(true);

            if (res.cancelled()) {
                this->setStatus("Request cancelled.");
                return;
            }

            if (!res.ok()) {
                if (auto errJson = res.json(); errJson.isOk()) {
                    if (auto errMsg = errJson.unwrap()["error"]["message"].asString(); errMsg.isOk()) {
                        this->setStatus(fmt::format("Err {}: {}", res.code(), errMsg.unwrap()));
                        return;
                    }
                }
                if (auto rawErr = res.string(); rawErr.isOk() && !rawErr.unwrap().empty()) {
                    this->setStatus(fmt::format("Err {}: {}", res.code(), rawErr.unwrap()));
                    return;
                }
                this->setStatus(fmt::format("HTTP Error: {}", res.code()));
                return;
            }

            auto jsonRes = res.json();
            if (jsonRes.isErr()) {
                this->setStatus("Invalid JSON response.");
                return;
            }

            auto& root = jsonRes.unwrap();
            auto textOpt = root["content"][0]["text"].asString();
            if (textOpt.isErr()) {
                this->setStatus("No output from AI.");
                return;
            }

            std::string gdStr = cleanObjectString(textOpt.unwrap());
            if (gdStr.empty() || !m_editorUI || !m_editorUI->m_editorLayer) {
                this->setStatus("Empty object string.");
                return;
            }

            m_editorUI->m_editorLayer->createObjectsFromString(gdStr, true, true);
            this->setStatus("Objects added to level!");
        });
    }

public:
    static AIChatPopup* create(EditorUI* editorUI) {
        auto ret = new AIChatPopup();
        if (ret->init(editorUI)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(AIEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;

        auto winSize = CCDirector::get()->getWinSize();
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
        if (auto popup = AIChatPopup::create(this)) {
            popup->show();
        }
    }
};
