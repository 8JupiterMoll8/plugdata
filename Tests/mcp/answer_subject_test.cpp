// Night 2026-12-03 (owner): the canvas robot stays quiet while a widget speaks. When a widget's talk line (an askable ai.* widget the pill is
// docked in or that she selected) or an ai.answer is the subject of the turn, the after-answer view shows no bubble and no keep / no / another /
// words row; the head stays (it looks toward the widget). A turn about plain boxes keeps today's view. JUCE-free (Source/Mcp/McpAnswerSubject.h).
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpAnswerSubject.h"

#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using namespace mcp;

namespace {

void nameOfTheAnswerWidget()
{
    CHECK(isAnswerWidgetName("ai.answer"));
    CHECK(isAnswerWidgetName("ai-answer"));         // the legacy dash
    CHECK(isAnswerWidgetName("ai.answer:gfx"));     // pd-lua's shadow class
    CHECK(isAnswerWidgetName("ai-answer:gfx"));
    CHECK(isAnswerWidgetName("ai.answer.pd"));      // the wrapper abstraction's file
    CHECK(!isAnswerWidgetName("ai.answers"));
    CHECK(!isAnswerWidgetName("ai.answer2"));
    CHECK(!isAnswerWidgetName("xai.answer"));
    CHECK(!isAnswerWidgetName("ai.midi5"));
    CHECK(!isAnswerWidgetName("lop~"));
    CHECK(!isAnswerWidgetName(""));
}

void onlyAShowSpeaks()
{
    // the words the server sends to ai.answer: ghost (show) speaks, dump (read) and unghost (withdraw) do not
    CHECK(answerWidgetSpeaks("ai.answer", "ghost"));
    CHECK(answerWidgetSpeaks("ai.answer", "ghostn"));
    CHECK(answerWidgetSpeaks("ai.answer", "ghostname"));
    CHECK(!answerWidgetSpeaks("ai.answer", "dump"));
    CHECK(!answerWidgetSpeaks("ai.answer", "unghost"));
    CHECK(!answerWidgetSpeaks("ai.answer", "op"));
    CHECK(!answerWidgetSpeaks("ai.midi5", "ghost")); // another widget's ghost is its own business
    CHECK(!answerWidgetSpeaks("ai.draw", "ghostn"));
    CHECK(!answerWidgetSpeaks("", "ghost"));
}

void plainBoxesKeepTodaysView()
{
    AnswerSubjectFacts f; // nothing about a widget
    CHECK(answerSubjectOf(f) == AnswerSubject::Boxes);
    // a widget answer that ALSO changed boxes keeps the bubble and the keys (review 2026-12-04)
    {
        auto const both = afterAnswerParts(AnswerSubject::WidgetTalkLine, true, 1);
        CHECK(both.bubble && both.keys);
        auto const onlyWidget = afterAnswerParts(AnswerSubject::WidgetTalkLine, true, 0);
        CHECK(!onlyWidget.bubble && !onlyWidget.keys);
    }
    auto const keys = afterAnswerParts(AnswerSubject::Boxes, true);
    CHECK(keys.head && keys.bubble && keys.keys);
    auto const explain = afterAnswerParts(AnswerSubject::Boxes, false); // a pure explanation: no keys (mcp::answerKeysShown said so)
    CHECK(explain.head && explain.bubble && !explain.keys);
}

void aWidgetTalkLineIsQuiet()
{
    AnswerSubjectFacts selected;
    selected.selectionIsAskableWidget = true;
    CHECK(answerSubjectOf(selected) == AnswerSubject::WidgetTalkLine);
    AnswerSubjectFacts docked;
    docked.pillDockedInWidget = true;
    CHECK(answerSubjectOf(docked) == AnswerSubject::WidgetTalkLine);
    for (bool keysWanted : { true, false }) { // whatever the keys would have been
        auto const p = afterAnswerParts(AnswerSubject::WidgetTalkLine, keysWanted);
        CHECK(p.head);
        CHECK(!p.bubble);
        CHECK(!p.keys);
        CHECK(p.looksAtSubject);
    }
}

void anAnswerWidgetIsQuiet()
{
    AnswerSubjectFacts selected;
    selected.selectionIsAnswerWidget = true;
    CHECK(answerSubjectOf(selected) == AnswerSubject::AnswerWidget);
    AnswerSubjectFacts spoke; // she asked about a plain box, the AI answered with an ai.answer: that widget is the subject of the turn
    spoke.answerWidgetSpoke = true;
    CHECK(answerSubjectOf(spoke) == AnswerSubject::AnswerWidget);
    for (bool keysWanted : { true, false }) {
        auto const p = afterAnswerParts(AnswerSubject::AnswerWidget, keysWanted);
        CHECK(p.head && !p.bubble && !p.keys && p.looksAtSubject);
    }
}

void theAnswerWidgetWinsOverTheTalkLine()
{
    AnswerSubjectFacts both;
    both.selectionIsAskableWidget = true;
    both.answerWidgetSpoke = true;
    CHECK(answerSubjectOf(both) == AnswerSubject::AnswerWidget);
}

void quietOnlyForWidgets()
{
    for (auto s : { AnswerSubject::WidgetTalkLine, AnswerSubject::AnswerWidget })
        CHECK(answerIsQuiet(s));
    CHECK(!answerIsQuiet(AnswerSubject::Boxes));
}

} // namespace

int main()
{
    nameOfTheAnswerWidget();
    onlyAShowSpeaks();
    plainBoxesKeepTodaysView();
    aWidgetTalkLineIsQuiet();
    anAnswerWidgetIsQuiet();
    theAnswerWidgetWinsOverTheTalkLine();
    quietOnlyForWidgets();
    if (failures) {
        std::printf("answer_subject_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("answer_subject_test: ok\n");
    return 0;
}
