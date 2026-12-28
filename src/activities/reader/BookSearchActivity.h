#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "BookSearchSelection.h"
#include "BookTextScanner.h"
#include "activities/UiListActivity.h"

class Epub;

// Searches every chapter for one word or phrase on a worker task, showing a
// progress bar, then lists the matches. Choosing one hands the
// list and the choice to `selection`, so Back from the match shows the same
// results without a second search. If `selection` already holds a
// list when this opens, that list is shown again.
class BookSearchActivity final : public UiListActivity {
 public:
  BookSearchActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> epub,
                     std::string query, BookSearchSelection& selection);
  ~BookSearchActivity() override;

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == State::Searching; }
  bool isReaderActivity() const override { return true; }
  bool allowPowerAsConfirmInReaderMode() const override { return true; }

 protected:
  int listCount() const override { return state == State::Results ? static_cast<int>(scanner.hits.size()) : 0; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void onBackButton() override;
  void drawChrome() override;
  void drawFooter() override;

 private:
  enum class State : uint8_t { Searching, Results, Failed };

  // Owns the scanner from start until joined; the other tasks read only the atomics.
  struct Worker {
    TaskHandle_t task = nullptr;
    SemaphoreHandle_t done = nullptr;
    bool psramStack = false;
    std::atomic<bool> cancel{false};
    std::atomic<bool> finished{false};
    std::atomic<uint8_t> percent{0};
    bool failed = false;  // valid once joined
  };

  bool startWorker();
  void joinWorker();
  static void workerMain(void* param);
  bool searchBook();
  Rect headerRect() const;
  const char* chapterTitle(int16_t tocIndex);
  static void provideRow(void* user, uint16_t index, freeink::ui::ListItem& item);

  std::shared_ptr<Epub> epub;
  std::string query;
  BookSearchSelection& selection;  // owned by the reader, which outlives this activity
  BookTextScanner scanner;
  Worker worker;
  std::atomic<State> state{State::Searching};
  bool picked = false;
  uint8_t drawnPercent = 0;
  uint32_t drawnMs = 0;

  struct Title {
    int16_t index = -1;
    char title[62] = {};
  };
  std::array<Title, 8> titles;
  char rowValue[8] = {};
};
