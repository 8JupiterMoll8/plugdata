/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// The canvas robot stays quiet while a widget speaks (night 2026-12-03, owner). JUCE-free, unit-tested by Tests/mcp/answer_subject_test.cpp.
//
// The after-answer view (CanvasMcpTalkLine.cpp: his head, the blue bubble, the keep / no / another / words row) is for a turn about
// BOXES. When the subject of the turn is a widget that already speaks on its own (an ai.* widget's talk line, or an ai.answer: its words
// card, its sentence), a second voice on the canvas only competes with it: no bubble and no keys. The head stays, looking toward the
// widget (the view stands right of its subject, so the pupils already look left at it).
//
// The facts, all known to the bridge (C++ is the truth):
//   selectionIsAskableWidget   the one selected box is an askable ai.* widget (McpWidgetFocus.h widgetTargetOfBox): the pill is its talk line
//   pillDockedInWidget         the pill is docked in a widget's own talk line (the chip's focus word asked for it)
//   selectionIsAnswerWidget    the one selected box is an ai.answer
//   answerWidgetSpoke          a /pd/widget_call put an answer on an ai.answer (ghost, ghostn, ghostname) since this prompt was sent:
//                              the widget is the answer, whatever box she asked about

#include <cstring>
#include <string>
#include <string_view>

#include <cstddef>

namespace mcp {

enum class AnswerSubject { Boxes, WidgetTalkLine, AnswerWidget };

struct AnswerSubjectFacts {
    bool selectionIsAskableWidget = false;
    bool pillDockedInWidget = false;
    bool selectionIsAnswerWidget = false;
    bool answerWidgetSpoke = false;
};

// Is a box of this class or abstraction name the ai.answer widget? `ai.answer`, the legacy `ai-answer`, pd-lua's shadow class `ai.answer:gfx`,
// the wrapper abstraction's file `ai.answer.pd`. Exact: `ai.answers` and `ai.answer2` are other things.
inline bool isAnswerWidgetName(std::string_view name)
{
    auto const endsWith = [&name](std::string_view suffix) { return name.size() > suffix.size() && name.substr(name.size() - suffix.size()) == suffix; };
    if (endsWith(":gfx")) name.remove_suffix(4);
    else if (endsWith(".pd")) name.remove_suffix(3);
    return name == "ai.answer" || name == "ai-answer";
}

// Does this word, sent to this widget through /pd/widget_call, put an answer on the artist's screen? Only a show (ghost, ghostn, ghostname) on
// an ai.answer does: a read (dump) and a withdraw (unghost) are not the widget speaking.
inline bool answerWidgetSpeaks(std::string_view widget, std::string_view word)
{
    if (!isAnswerWidgetName(widget)) return false;
    return word == "ghost" || word == "ghostn" || word == "ghostname";
}

// The subject of the turn. The ai.answer wins: it is what the AI said last; the talk line was only where she asked.
inline AnswerSubject answerSubjectOf(AnswerSubjectFacts const& f)
{
    if (f.selectionIsAnswerWidget || f.answerWidgetSpoke) return AnswerSubject::AnswerWidget;
    if (f.selectionIsAskableWidget || f.pillDockedInWidget) return AnswerSubject::WidgetTalkLine;
    return AnswerSubject::Boxes;
}

inline bool answerIsQuiet(AnswerSubject s)
{
    return s != AnswerSubject::Boxes;
}

struct AfterAnswerParts {
    bool head = true;
    bool bubble = true;
    bool keys = true;
    bool looksAtSubject = false; // the head's pupils toward the widget (the view stands right of its subject: left)
};

// What the view draws. `keysWanted`: mcp::answerKeysShown for boxes (false for a pure explanation).
// `boxesChanged`: boxes the AI changed this turn (AnswerMarks). Review 2026-12-04: a widget answer that ALSO turned boxes keeps the bubble and the keys,
// so the change is announced and has its one-click no.
inline AfterAnswerParts afterAnswerParts(AnswerSubject s, bool keysWanted, std::size_t boxesChanged = 0)
{
    AfterAnswerParts p;
    if (answerIsQuiet(s) && boxesChanged == 0) {
        p.bubble = false;
        p.keys = false;
        p.looksAtSubject = true;
        return p;
    }
    p.keys = keysWanted;
    return p;
}

} // namespace mcp
