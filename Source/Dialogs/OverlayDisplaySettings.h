#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <utility>
#include <vector> // MCP-CARRIED(overlay-ai-toggles)

#include "Constants.h"
#include "PluginEditor.h"
#include "LookAndFeel.h"
#include "Components/PropertiesPanel.h"

class OverlayDisplaySettings final : public Component
    , public Value::Listener {
public:
    class OverlaySelector final : public Component
        , public Button::Listener {
        enum ButtonType {
            Edit = 0,
            Lock,
            Alt
        };
        OwnedArray<SmallIconButton> buttons { new SmallIconButton("edit"), new SmallIconButton("lock"), new SmallIconButton("alt") };

        Label textLabel;
        String groupName;
        String settingName;
        String toolTip;
        DynamicObject::Ptr overlayState;
        Overlay group;

    public:
        OverlaySelector(DynamicObject::Ptr settings, Overlay const groupType, String nameOfSetting, String nameOfGroup, String toolTipString)
            : groupName(std::move(nameOfGroup))
            , settingName(std::move(nameOfSetting))
            , toolTip(std::move(toolTipString))
            , overlayState(settings)
            , group(groupType)
        {
            auto controlVisibility = [this](String const& mode) {
                if (settingName == "origin" || settingName == "border" || mode == "edit" || mode == "lock" || mode == "alt") {
                    return true;
                }

                return false;
            };

            for (auto* button : buttons) {
                addAndMakeVisible(button);
                button->setVisible(controlVisibility(button->getName()));
                button->addListener(this);
            }

            buttons[Edit]->setButtonText(Icons::Edit);
            buttons[Lock]->setButtonText(Icons::Lock);
            buttons[Alt]->setButtonText(Icons::Eye);

            auto const lowerCaseToolTip = toolTip.toLowerCase();

            buttons[Edit]->setTooltip("Show " + lowerCaseToolTip + " in edit mode");
            buttons[Lock]->setTooltip("Show " + lowerCaseToolTip + " in lock mode");
            buttons[Alt]->setTooltip("Show " + lowerCaseToolTip + " when overlay button is active");

            textLabel.setText(groupName, dontSendNotification);
            textLabel.setTooltip(toolTip);
            textLabel.setFont(Font(FontOptions(14)));
            addAndMakeVisible(textLabel);

            auto const editState = static_cast<int>(settings->getProperty("edit"));
            auto const lockState = static_cast<int>(settings->getProperty("lock"));
            auto const altState = static_cast<int>(settings->getProperty("alt"));

            buttons[Edit]->setToggleState(static_cast<bool>(editState & group), dontSendNotification);
            buttons[Lock]->setToggleState(static_cast<bool>(lockState & group), dontSendNotification);
            buttons[Alt]->setToggleState(static_cast<bool>(altState & group), dontSendNotification);

            setSize(200, 30);
        }

        void buttonClicked(Button* button) override
        {
            auto const name = button->getName();

            int buttonBit = overlayState->getProperty(name);

            button->setToggleState(!button->getToggleState(), dontSendNotification);

            if (button->getToggleState()) {
                buttonBit = buttonBit | group;
            } else {
                buttonBit = buttonBit & ~group;
            }

            overlayState->setProperty(name, buttonBit);
            SettingsFile::getInstance()->triggerSettingsChange("overlays");
        }

        void resized() override
        {
            auto bounds = Rectangle<int>(4, 0, 30, 30);

            textLabel.setBounds(bounds.withWidth(getWidth() / 2.0));
            bounds.translate(getWidth() / 2.0 - 12, 0);

            buttons[Edit]->setBounds(bounds);
            bounds.translate(25, 0);
            buttons[Lock]->setBounds(bounds);
            bounds.translate(25, 0);
            buttons[Alt]->setBounds(bounds);
            bounds.translate(25, 0);
        }
    };

    explicit OverlayDisplaySettings()
    {
        auto overlayTree = SettingsFile::getInstance()->getProperty<DynamicObject>("overlays");

        canvasLabel.setText("Canvas", dontSendNotification);
        canvasLabel.setFont(Fonts::getSemiBoldFont().withHeight(14));
        addAndMakeVisible(canvasLabel);

        objectLabel.setText("Object", dontSendNotification);
        objectLabel.setFont(Fonts::getSemiBoldFont().withHeight(14));
        addAndMakeVisible(objectLabel);

        connectionLabel.setText("Connection", dontSendNotification);
        connectionLabel.setFont(Fonts::getSemiBoldFont().withHeight(14));
        addAndMakeVisible(connectionLabel);

        aiLabel.setText("Alphi on the canvas", dontSendNotification); // MCP-CARRIED(overlay-ai-toggles): fork night B, the panel by meaning (v39)
        aiLabel.setFont(Fonts::getSemiBoldFont().withHeight(14));
        addAndMakeVisible(aiLabel);

        canvas.add(new OverlaySelector(overlayTree, Origin, "origin", "Origin", "Origin point of canvas"));
        canvas.add(new OverlaySelector(overlayTree, Border, "border", "Border", "Plugin / window workspace size"));

        object.add(new OverlaySelector(overlayTree, ActivationState, "activation_state", "Activity", "Object activity"));
        object.add(new OverlaySelector(overlayTree, Index, "index", "Index", "Object index in patch"));

        connection.add(new OverlaySelector(overlayTree, ConnectionActivity, "connection_activity", "Activity", "Connection activity"));
        connection.add(new OverlaySelector(overlayTree, Direction, "direction", "Direction", "Direction of connections"));
        connection.add(new OverlaySelector(overlayTree, Order, "order", "Order", "Trigger order of multiple outlets"));
        connection.add(new OverlaySelector(overlayTree, Behind, "behind", "Behind", "Connection cables behind objects"));

        // MCP-CARRIED(overlay-ai-toggles): fork night B, sorted by meaning (picture v39): his ideas / what he did / structure / yours.
        // The same settings bits and keys as before; only the order and the names changed (the old name is in each tooltip).
        aiGroup.add(new OverlaySelector(overlayTree, AIGhosts, "ai_ghosts", "Ghosts", "His ideas: proposed changes, not in the patch yet"));
        aiGroup.add(new OverlaySelector(overlayTree, AIAnnotations, "ai_annotations", "Tags", "What he did: his words on the boxes; an old tag turns grey (was: Notes)"));
        aiGroup.add(new OverlaySelector(overlayTree, AIState, "ai_state", "Marks", "What he did: a shape on a box he changed, proposed or found wrong (was: Markers)"));
        aiGroup.add(new OverlaySelector(overlayTree, AIHud, "ai_hud", "Steps", "What he did: the status line of his steps (was: Cinema HUD)"));
        aiGroup.add(new OverlaySelector(overlayTree, AIRegions, "ai_regions", "Groups", "Structure: the parts of the patch, named (was: Regions)"));
        aiGroup.add(new OverlaySelector(overlayTree, AIReferences, "ai_references", "Pictures", "Yours: the pictures you pasted, he can look again (was: References)"));
        aiGroup.add(new OverlaySelector(overlayTree, AISketch, "ai_sketch", "Sketch", "Yours: the pen layer (switched off for now)"));
        for (auto const& [title, first] : { std::pair<char const*, int> { "HIS IDEAS", 0 }, { "WHAT HE DID", 1 }, { "STRUCTURE", 4 }, { "YOURS", 5 } }) {
            auto* section = aiSections.add(new Label());
            section->setText(title, dontSendNotification);
            section->setFont(Fonts::getSemiBoldFont().withHeight(11));
            section->setAlpha(0.6f);
            aiSectionFirst.push_back(first);
            addAndMakeVisible(section);
        }
        // The one "calm" switch (settings overlays.ai_calm): his tags but the newest go grey, his groups, ideas and marks step back.
        calmValue = static_cast<bool>(overlayTree->getProperty("ai_calm"));
        calmValue.addListener(this);
        calmToggle.reset(new PropertiesPanel::BoolComponent("Calm", calmValue, { "No", "Yes" }));
        calmToggle->setTooltip("Calm: only his newest tag in colour; his groups, ideas and marks step back. Your notes stay as they are.");
        addAndMakeVisible(*calmToggle);

        debugModeValue.referTo(SettingsFile::getInstance()->getPropertyAsValue("debug_connections"));
        debugModeValue.addListener(this);
        connectionDebugToggle.reset(new PropertiesPanel::BoolComponent("Debug", debugModeValue, { "No", "Yes" }));
        connectionDebugToggle->setTooltip("Enable connection debugging tooltips");
        addAndMakeVisible(*connectionDebugToggle);

        groups[0] = &canvas;
        groups[1] = &object;
        groups[2] = &connection;
        groups[3] = &aiGroup; // MCP-CARRIED(overlay-ai-toggles)

        for (auto const& group : groups) {
            for (auto const& item : *group) {
                addAndMakeVisible(item);
            }
        }
        setSize(500, 380); // MCP-CARRIED(overlay-ai-toggles): fork night B, four section names and the calm row
    }

    void valueChanged(Value& v) override
    {
        if (v.refersToSameSourceAs(debugModeValue)) {
            set_plugdata_debugging_enabled(getValue<bool>(debugModeValue));
        }
        if (v.refersToSameSourceAs(calmValue)) { // MCP-CARRIED(overlay-ai-toggles): fork night B, the calm switch
            SettingsFile::getInstance()->getProperty<DynamicObject>("overlays")->setProperty("ai_calm", getValue<bool>(calmValue) ? 1 : 0);
            SettingsFile::getInstance()->triggerSettingsChange("overlays");
        }
    }

    void resized() override
    {
        auto bounds = getLocalBounds().reduced(6, 0).withTrimmedTop(24); // MCP-CARRIED(overlay-ai-toggles)

        constexpr auto labelHeight = 26;
        constexpr auto itemHeight = 28;

        auto colWidth = bounds.getWidth() / 3; // MCP-CARRIED(overlay-ai-toggles)
        auto col1 = bounds.removeFromLeft(colWidth).withTrimmedRight(4);
        auto col2 = bounds.removeFromLeft(colWidth).withTrimmedLeft(2).withTrimmedRight(2);
        auto col3 = bounds.withTrimmedLeft(4);

        canvasLabel.setBounds(col1.removeFromTop(labelHeight)); // MCP-CARRIED(overlay-ai-toggles)
        for (auto const& item : canvas) {
            item->setBounds(col1.removeFromTop(itemHeight)); // MCP-CARRIED(overlay-ai-toggles)
        }

        col1.removeFromTop(2); // MCP-CARRIED(overlay-ai-toggles)
        objectLabel.setBounds(col1.removeFromTop(labelHeight));
        for (auto const& item : object) {
            item->setBounds(col1.removeFromTop(itemHeight)); // MCP-CARRIED(overlay-ai-toggles)
        }

        connectionLabel.setBounds(col2.removeFromTop(labelHeight)); // MCP-CARRIED(overlay-ai-toggles)
        for (auto const& item : connection) {
            item->setBounds(col2.removeFromTop(itemHeight)); // MCP-CARRIED(overlay-ai-toggles)
        }

        connectionDebugToggle->setBounds(col2.removeFromTop(itemHeight)); // MCP-CARRIED(overlay-ai-toggles)

        aiLabel.setBounds(col3.removeFromTop(labelHeight));
        calmToggle->setBounds(col3.removeFromTop(itemHeight)); // MCP-CARRIED(overlay-ai-toggles): fork night B, calm first, then the sections
        col3.removeFromTop(4);
        for (int i = 0; i < aiGroup.size(); ++i) {
            for (size_t k = 0; k < aiSectionFirst.size(); ++k)
                if (aiSectionFirst[k] == i)
                    aiSections[static_cast<int>(k)]->setBounds(col3.removeFromTop(18));
            aiGroup[i]->setBounds(col3.removeFromTop(itemHeight));
        }
    }

    void paint(Graphics& g) override
    {
        auto const& colours = getThemeColours(*this);

        g.setColour(colours.popupMenuTextColour);
        g.setFont(Fonts::getBoldFont().withHeight(15));
        g.drawText("Overlays", 0, 0, getWidth(), 24, Justification::centred);

        g.setColour(colours.toolbarOutlineColour);
        g.drawLine(4, 24, getWidth() - 8, 24);

        for (auto const& group : groups) {
            if (group->isEmpty()) continue; // MCP-CARRIED(overlay-ai-toggles)
            auto groupBounds = group->getFirst()->getBounds().getUnion(group->getLast()->getBounds());

            bool const isConnectionGroup = group == &connection;
            if (isConnectionGroup) {
                groupBounds = groupBounds.withTrimmedBottom(-28);
            }

            // draw background rectangle
            g.setColour(colours.popupMenuBackgroundColour.contrasting(0.035f));
            g.fillRoundedRectangle(groupBounds.toFloat(), Corners::largeCornerRadius);

            // draw outline rectangle
            g.setColour(colours.toolbarOutlineColour);
            g.drawRoundedRectangle(groupBounds.toFloat(), Corners::largeCornerRadius, 1.0f);

            // draw lines between items
            for (auto const& item : *group) {
                if (group->size() >= 2 && (item != group->getLast() || isConnectionGroup))
                    g.drawHorizontalLine(item->getBottom(), groupBounds.getX(), groupBounds.getRight());
            }
        }
    }

    static void show(PluginEditor* editor, Rectangle<int> const bounds)
    {
        if (isShowing)
            return;

        isShowing = true;

        auto overlayDisplaySettings = std::make_unique<OverlayDisplaySettings>();
        editor->showCalloutBox(std::move(overlayDisplaySettings), bounds);
    }

    ~OverlayDisplaySettings() override
    {
        isShowing = false;
    }

private:
    static inline bool isShowing = false;

    Label canvasLabel, objectLabel, connectionLabel, aiLabel; // MCP-CARRIED(overlay-ai-toggles)

    StackArray<OwnedArray<OverlaySelector>*, 4> groups; // MCP-CARRIED(overlay-ai-toggles)

    OwnedArray<OverlaySelector> canvas;
    OwnedArray<OverlaySelector> object;
    OwnedArray<OverlaySelector> connection;
    OwnedArray<OverlaySelector> aiGroup; // MCP-CARRIED(overlay-ai-toggles)

    Value debugModeValue;
    std::unique_ptr<PropertiesPanel::BoolComponent> connectionDebugToggle;
    Value calmValue;                                           // MCP-CARRIED(overlay-ai-toggles): fork night B
    std::unique_ptr<PropertiesPanel::BoolComponent> calmToggle; // the one calm switch
    OwnedArray<Label> aiSections;                              // his ideas / what he did / structure / yours
    std::vector<int> aiSectionFirst;                           // the first aiGroup row of each section

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OverlayDisplaySettings)
};
