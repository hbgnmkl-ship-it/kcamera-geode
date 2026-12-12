#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <algorithm>

#ifdef _WIN32
#include "CameraCapture.hpp"
#include <vector>

using namespace geode::prelude;

class KcameraPreview final : public CCNode {
public:
    static KcameraPreview* create() {
        auto ret = new KcameraPreview();
        if (ret && ret->init()) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        setContentSize({320.f, 180.f});
        setAnchorPoint({0.f, 0.f});
        m_frame = CCLayerColor::create({0, 0, 0, 220}, 320.f, 180.f);
        m_frame->setAnchorPoint({0.f, 0.f});
        m_frame->setPosition({0.f, 0.f});
        addChild(m_frame);
        m_message = CCLabelBMFont::create("Starting camera...", "bigFont.fnt");
        if (m_message) { m_message->setScale(.28f); m_message->setPosition({160.f, 90.f}); addChild(m_message, 2); }
        schedule(schedule_selector(KcameraPreview::updateFrame), 1.f / 15.f);
        return true;
    }

    bool start(std::string& error) {
        auto cameraIndex = Mod::get()->getSettingValue<int64_t>("camera-index");
        auto outputFormat = Mod::get()->getSettingValue<int64_t>("output-format");
        auto resolution = Mod::get()->getSettingValue<int64_t>("camera-resolution");
        if (!m_camera.start(error, static_cast<unsigned int>(cameraIndex), static_cast<unsigned int>(outputFormat), static_cast<unsigned int>(resolution))) {
            Mod::get()->setSavedValue("camera-last-error", error);
            return false;
        }
        Mod::get()->setSavedValue("camera-last-error", std::string());
        if (m_message) m_message->setString("");
        this->applySettings();
        return true;
    }

    void applySettings() {
        auto size = CCDirector::sharedDirector()->getWinSize();
        auto percent = static_cast<float>(Mod::get()->getSettingValue<int64_t>("preview-size"));
        auto xPercent = static_cast<float>(Mod::get()->getSettingValue<int64_t>("position-x"));
        auto yPercent = static_cast<float>(Mod::get()->getSettingValue<int64_t>("position-y"));
        auto fps = static_cast<float>(Mod::get()->getSettingValue<int64_t>("preview-fps"));
        auto width = size.width * percent / 100.f;
        auto height = width * 9.f / 16.f;
        setScale(width / 320.f);
        setPosition({(size.width - width) * xPercent / 100.f,
                     (size.height - height) * yPercent / 100.f});
        unschedule(schedule_selector(KcameraPreview::updateFrame));
        schedule(schedule_selector(KcameraPreview::updateFrame), 1.f / std::max(1.f, fps));
    }

    void showError(std::string const& error) {
        if (m_message) m_message->setString(error.c_str());
    }

    void stop() { m_camera.stop(); }
    bool isRunning() const { return m_camera.width() > 0; }

    void updateFrame(float) {
        if (!m_camera.width()) return;
        std::vector<std::uint8_t> pixels;
        if (!m_camera.takeLatestFrame(pixels)) return;
        const auto frameWidth = m_camera.outputWidth();
        const auto frameHeight = m_camera.outputHeight();
        auto texture = new CCTexture2D();
        if (!texture->initWithData(pixels.data(), kCCTexture2DPixelFormat_RGBA8888, frameWidth, frameHeight,
                                   {static_cast<float>(frameWidth), static_cast<float>(frameHeight)})) {
            delete texture;
            return;
        }
        texture->m_bHasPremultipliedAlpha = false;
        if (!m_image) {
            m_image = CCSprite::createWithTexture(texture);
            m_image->setAnchorPoint({.5f, .5f});
            m_image->setPosition({0.f, 0.f});
            addChild(m_image, 1);
        } else {
            m_image->setTexture(texture);
        }
        // Cocos may report a sprite's point size differently from the pixel
        // dimensions passed to initWithData (for example with HD scaling).
        // Fit it explicitly so the live picture covers the entire black box.
        auto imageSize = m_image->getContentSize();
        if (imageSize.width > 0.f && imageSize.height > 0.f) {
            m_image->setScaleX(320.f / imageSize.width);
            m_image->setScaleY(180.f / imageSize.height);
        }
        m_image->setAnchorPoint({0.f, 0.f});
        m_image->setPosition({0.f, 0.f});
        texture->release();
        if (m_message) m_message->setVisible(false);
    }

    void onExit() override {
        stop();
        CCNode::onExit();
    }

private:
    CameraCapture m_camera;
    CCLayerColor* m_frame = nullptr;
    CCSprite* m_image = nullptr;
    CCLabelBMFont* m_message = nullptr;
};

class $modify(KcameraPlayLayer, PlayLayer) {
    struct Fields {
        KcameraPreview* preview = nullptr;
    };

public:
    void onEnter() override {
        PlayLayer::onEnter();
        syncCameraPreview();
    }

    void onExit() override {
        if (m_fields->preview) {
            m_fields->preview->removeFromParentAndCleanup(true);
            m_fields->preview = nullptr;
        }
        PlayLayer::onExit();
    }

    bool syncCameraPreview() {
        auto enabled = Mod::get()->getSettingValue<bool>("camera-enabled");
        if (!enabled) {
            if (m_fields->preview) {
                m_fields->preview->removeFromParentAndCleanup(true);
                m_fields->preview = nullptr;
            }
            return false;
        }
        if (m_fields->preview) {
            m_fields->preview->applySettings();
            return m_fields->preview->isRunning();
        }

        auto preview = KcameraPreview::create();
        if (!preview) return false;
        m_fields->preview = preview;
        preview->applySettings();
        addChild(preview, 10000);
        std::string error;
        if (!preview->start(error)) {
            preview->showError(error);
            log::warn("Kcamera could not start webcam: {}", error);
            return false;
        }
        return true;
    }

    bool restartCameraPreview() {
        if (m_fields->preview) {
            m_fields->preview->removeFromParentAndCleanup(true);
            m_fields->preview = nullptr;
        }
        return syncCameraPreview();
    }

    void suspendCameraPreview() {
        if (m_fields->preview) {
            m_fields->preview->removeFromParentAndCleanup(true);
            m_fields->preview = nullptr;
        }
    }
};

class KcameraSettingsPanel final : public geode::Popup {
public:
    static KcameraSettingsPanel* create(PauseLayer* pauseLayer) {
        auto ret = new KcameraSettingsPanel();
        if (ret && ret->init(pauseLayer)) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool init(PauseLayer* pauseLayer) {
        m_pauseLayer = pauseLayer;
        if (!Popup::init(760.f, 500.f)) return false;

        m_cameraNames = CameraCapture::enumerateDevices();
        constexpr float panelW = 760.f, panelH = 500.f;
        // Geode positions the popup content layer at the window center. Give
        // it a centered anchor so the 0..panelW/0..panelH controls stay inside
        // the popup instead of being pushed off the right and bottom edges.
        m_mainLayer->setAnchorPoint({.5f, .5f});
        m_mainLayer->setScale(.8f);
        m_bgSprite->setPosition({panelW / 2.f, panelH / 2.f});
        this->setTitle("Kcamera Settings");

        auto hint = CCLabelBMFont::create("Changes apply right away. Use + and - to adjust.", "bigFont.fnt");
        hint->setScale(.3f);
        hint->setPosition({panelW / 2.f, panelH - 56.f});
        m_mainLayer->addChild(hint, 2);

        const char* names[] = {"Camera", "Resolution", "Preview size", "Left to right", "Bottom to top", "Output format", "Preview FPS"};
        const float rowY[] = {panelH - 105.f, panelH - 150.f, panelH - 195.f, panelH - 240.f,
                              panelH - 285.f, panelH - 330.f, panelH - 375.f};
        auto menu = m_buttonMenu;

        for (int i = 0; i < 7; ++i) {
            auto name = CCLabelBMFont::create(names[i], "bigFont.fnt");
            name->setAnchorPoint({0.f, .5f});
            name->setScale(.34f);
            name->setPosition({28.f, rowY[i]});
            m_mainLayer->addChild(name, 2);

            auto minusLabel = CCLabelBMFont::create("-", "bigFont.fnt");
            minusLabel->setScale(.65f);
            auto minus = CCMenuItemLabel::create(minusLabel, this, menu_selector(KcameraSettingsPanel::onControl));
            minus->setTag(1 + i * 2);
            minus->setPosition({250.f, rowY[i]});
            menu->addChild(minus);

            m_values[i] = CCLabelBMFont::create("", "bigFont.fnt");
            m_values[i]->setScale(.31f);
            m_values[i]->setPosition({325.f, rowY[i]});
            if (i == 0) m_values[i]->setScale(.2f);
            m_mainLayer->addChild(m_values[i], 2);

            auto plusLabel = CCLabelBMFont::create("+", "bigFont.fnt");
            plusLabel->setScale(.65f);
            auto plus = CCMenuItemLabel::create(plusLabel, this, menu_selector(KcameraSettingsPanel::onControl));
            plus->setTag(2 + i * 2);
            plus->setPosition({405.f, rowY[i]});
            menu->addChild(plus);
        }

        auto retryLabel = CCLabelBMFont::create("Retry camera", "bigFont.fnt");
        retryLabel->setScale(.34f);
        auto retry = CCMenuItemLabel::create(retryLabel, this, menu_selector(KcameraSettingsPanel::onControl));
        retry->setTag(100);
        retry->setPosition({120.f, 38.f});
        menu->addChild(retry);

        auto resetLabel = CCLabelBMFont::create("Reset", "bigFont.fnt");
        resetLabel->setScale(.34f);
        auto reset = CCMenuItemLabel::create(resetLabel, this, menu_selector(KcameraSettingsPanel::onControl));
        reset->setTag(101);
        reset->setPosition({260.f, 38.f});
        menu->addChild(reset);

        auto closeLabel = CCLabelBMFont::create("Exit", "bigFont.fnt");
        closeLabel->setScale(.34f);
        auto close = CCMenuItemLabel::create(closeLabel, this, menu_selector(KcameraSettingsPanel::onControl));
        close->setTag(102);
        close->setPosition({panelW - 75.f, 38.f});
        menu->addChild(close);

        constexpr float mapX = 500.f, mapY = 230.f, mapW = 220.f, mapH = 124.f;
        auto screen = CCLayerColor::create({24, 29, 42, 255}, mapW, mapH);
        screen->setAnchorPoint({0.f, 0.f});
        screen->setPosition({mapX, mapY});
        m_mainLayer->addChild(screen, 1);
        auto mapTitle = CCLabelBMFont::create("SCREEN PREVIEW", "bigFont.fnt");
        mapTitle->setScale(.38f);
        mapTitle->setPosition({mapX + mapW / 2.f, mapY + mapH + 27.f});
        m_mainLayer->addChild(mapTitle, 2);
        auto mapHint = CCLabelBMFont::create("Camera position and size", "bigFont.fnt");
        mapHint->setScale(.26f);
        mapHint->setPosition({mapX + mapW / 2.f, mapY - 17.f});
        m_mainLayer->addChild(mapHint, 2);
        auto previewTitle = CCLabelBMFont::create("LIVE FEED", "bigFont.fnt");
        previewTitle->setScale(.24f);
        previewTitle->setPosition({mapX + mapW / 2.f, panelH - 73.f});
        m_mainLayer->addChild(previewTitle, 2);
        restartSettingsPreview();

        refreshValues();
        return true;
    }

    void onClose(CCObject* sender) override {
        Popup::onClose(sender);
    }

    void onExit() override {
        if (m_preview) {
            m_preview->removeFromParentAndCleanup(true);
            m_preview = nullptr;
        }
        Popup::onExit();
        if (!m_restored) {
            m_restored = true;
            bool cameraStarted = false;
            if (Mod::get()->getSettingValue<bool>("camera-enabled")) {
                if (auto play = PlayLayer::get()) cameraStarted = static_cast<KcameraPlayLayer*>(play)->restartCameraPreview();
            }
            auto menu = m_pauseLayer ? m_pauseLayer->getChildByID("kcamera-buttons-menu") : nullptr;
            auto toggle = menu ? static_cast<CCMenuItemLabel*>(menu->getChildByID("kcamera-toggle-button")) : nullptr;
            if (toggle) {
                const bool enabled = Mod::get()->getSettingValue<bool>("camera-enabled");
                const auto error = Mod::get()->getSavedValue<std::string>("camera-last-error", "");
                static_cast<CCLabelBMFont*>(toggle->getLabel())->setString(
                    enabled ? ((cameraStarted || error.empty()) ? "Kcamera: ON" : "Kcamera: ERROR") : "Kcamera: OFF"
                );
            }
        }
    }

    void onControl(CCObject* sender) {
        auto tag = static_cast<CCNode*>(sender)->getTag();
        if (tag == 102) { onClose(sender); return; }
        if (tag == 100) {
            restartSettingsPreview();
            return;
        }
        if (tag == 101) {
            Mod::get()->setSettingValue("camera-index", int64_t(0));
            Mod::get()->setSettingValue("camera-resolution", int64_t(0));
            Mod::get()->setSettingValue("preview-size", int64_t(20));
            Mod::get()->setSettingValue("position-x", int64_t(88));
            Mod::get()->setSettingValue("position-y", int64_t(5));
            Mod::get()->setSettingValue("output-format", int64_t(0));
            Mod::get()->setSettingValue("preview-fps", int64_t(15));
            restartSettingsPreview();
            refreshValues();
            return;
        }

        const int row = (tag - 1) / 2;
        const int direction = (tag % 2) ? -1 : 1;
        const char* keys[] = {"camera-index", "camera-resolution", "preview-size", "position-x", "position-y", "output-format", "preview-fps"};
        const int minValues[] = {0, 0, 10, 0, 0, 0, 5};
        const int maxValues[] = {7, 2, 50, 100, 100, 5, 30};
        const int steps[] = {1, 1, 5, 5, 5, 1, 5};
        if (row < 0 || row >= 7) return;
        auto current = Mod::get()->getSettingValue<int64_t>(keys[row]);
        auto next = std::clamp<int64_t>(current + direction * steps[row], minValues[row], maxValues[row]);
        Mod::get()->setSettingValue(keys[row], next);
        if (row == 0 || row == 1 || row == 5) restartSettingsPreview();
        else if (m_preview) {
            m_preview->applySettings();
            setSettingsPreviewPosition();
        }
        refreshValues();
    }

private:
    void refreshValues() {
        auto mod = Mod::get();
        auto format = mod->getSettingValue<int64_t>("output-format");
        const char* formats[] = {"Auto", "YUY2", "NV12", "UYVY", "RGB24", "RGB32"};
        const char* resolutions[] = {"320 x 180", "640 x 360", "1280 x 720"};
        auto camera = mod->getSettingValue<int64_t>("camera-index");
        std::string cameraName = "No cameras found";
        if (camera >= 0 && static_cast<size_t>(camera) < m_cameraNames.size()) {
            cameraName = m_cameraNames[static_cast<size_t>(camera)];
            if (cameraName.size() > 20) cameraName = cameraName.substr(0, 18) + "..";
        }
        auto resolution = mod->getSettingValue<int64_t>("camera-resolution");
        std::string values[] = {
            fmt::format("{}: {}", camera, cameraName),
            resolutions[std::clamp<int64_t>(resolution, 0, 2)],
            fmt::format("{}%", mod->getSettingValue<int64_t>("preview-size")),
            fmt::format("{}%", mod->getSettingValue<int64_t>("position-x")),
            fmt::format("{}%", mod->getSettingValue<int64_t>("position-y")),
            formats[std::clamp<int64_t>(format, 0, 5)],
            fmt::format("{} FPS", mod->getSettingValue<int64_t>("preview-fps"))
        };
        for (int i = 0; i < 7; ++i) m_values[i]->setString(values[i].c_str());
    }

    void restartSettingsPreview() {
        if (m_preview) {
            m_preview->removeFromParentAndCleanup(true);
            m_preview = nullptr;
        }
        m_preview = KcameraPreview::create();
        if (!m_preview || !m_mainLayer) return;
        m_mainLayer->addChild(m_preview, 4);
        std::string error;
        if (!m_preview->start(error)) m_preview->showError(error);
        setSettingsPreviewPosition();
    }

    void setSettingsPreviewPosition() {
        if (!m_preview) return;
        constexpr float mapX = 500.f, mapY = 230.f, mapW = 220.f, mapH = 124.f;
        auto mod = Mod::get();
        const float percent = static_cast<float>(mod->getSettingValue<int64_t>("preview-size"));
        const float xPercent = static_cast<float>(mod->getSettingValue<int64_t>("position-x"));
        const float yPercent = static_cast<float>(mod->getSettingValue<int64_t>("position-y"));
        const float width = mapW * percent / 100.f;
        const float height = width * 9.f / 16.f;
        m_preview->setScale(width / 320.f);
        m_preview->setPosition({mapX + (mapW - width) * xPercent / 100.f,
                                mapY + (mapH - height) * yPercent / 100.f});
    }

    CCLabelBMFont* m_values[7]{};
    std::vector<std::string> m_cameraNames;
    KcameraPreview* m_preview = nullptr;
    PauseLayer* m_pauseLayer = nullptr;
    bool m_restored = false;
};

class $modify(KcameraPauseLayer, PauseLayer) {
    struct Fields {
        CCMenuItemLabel* kcameraButton = nullptr;
        CCMenuItemLabel* settingsButton = nullptr;
    };

    void customSetup() {
        PauseLayer::customSetup();

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto enabled = Mod::get()->getSettingValue<bool>("camera-enabled");
        auto cameraError = Mod::get()->getSavedValue<std::string>("camera-last-error", "");
        auto buttonLabel = CCLabelBMFont::create(
            enabled ? (cameraError.empty() ? "Kcamera: ON" : "Kcamera: ERROR") : "Kcamera: OFF",
            "bigFont.fnt"
        );
        if (!buttonLabel) return;
        buttonLabel->setScale(.38f);
        m_fields->kcameraButton = CCMenuItemLabel::create(buttonLabel, this, menu_selector(KcameraPauseLayer::onKcamera));
        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setID("kcamera-buttons-menu");
        menu->addChild(m_fields->kcameraButton);
        m_fields->kcameraButton->setPosition({winSize.width - 105.f, 28.f});
        m_fields->kcameraButton->setID("kcamera-toggle-button");

        auto settingsLabel = CCLabelBMFont::create("Settings", "bigFont.fnt");
        if (settingsLabel) {
            settingsLabel->setScale(.34f);
            m_fields->settingsButton = CCMenuItemLabel::create(settingsLabel, this, menu_selector(KcameraPauseLayer::onKcameraSettings));
            m_fields->settingsButton->setPosition({winSize.width - 190.f, 28.f});
            m_fields->settingsButton->setID("kcamera-settings-button");
            menu->addChild(m_fields->settingsButton);
        }
        addChild(menu, 1000);
    }

    void onResume(CCObject* sender) {
        PauseLayer::onResume(sender);
        if (Mod::get()->getSettingValue<bool>("camera-enabled")) {
            if (auto playLayer = PlayLayer::get()) {
                static_cast<KcameraPlayLayer*>(playLayer)->restartCameraPreview();
            }
        }
    }

    void onKcameraSettings(CCObject*) {
        if (auto playLayer = PlayLayer::get()) static_cast<KcameraPlayLayer*>(playLayer)->suspendCameraPreview();
        auto panel = KcameraSettingsPanel::create(this);
        if (panel) panel->show();
        else if (auto playLayer = PlayLayer::get()) static_cast<KcameraPlayLayer*>(playLayer)->restartCameraPreview();
    }

    void onKcamera(CCObject*) {
        auto enabled = !Mod::get()->getSettingValue<bool>("camera-enabled");
        Mod::get()->setSettingValue("camera-enabled", enabled);
        bool started = !enabled;
        if (auto playLayer = PlayLayer::get()) {
            auto hooked = static_cast<KcameraPlayLayer*>(playLayer);
            if (enabled) started = hooked->restartCameraPreview();
            else hooked->syncCameraPreview();
        }
        if (m_fields->kcameraButton) {
            static_cast<CCLabelBMFont*>(m_fields->kcameraButton->getLabel())->setString(
                enabled ? (started ? "Kcamera: ON" : "Kcamera: ERROR") : "Kcamera: OFF"
            );
        }
    }
};
#endif
