#include <EEPROM.h>
#include <LiquidCrystal.h>

#if defined(ARDUINO_ARCH_RENESAS_UNO)
#include <RTC.h>
const bool hasClock = true;
bool clockStarted = false;
#else
const bool hasClock = false;
#endif

const byte knobPin = A0;
const byte buttonPin = 8;
// Common-cathode RGB LED: D10 to red, D9 to green, and blue left open.
const byte redPin = 10;
const byte greenPin = 9;
LiquidCrystal screen(12, 11, 5, 4, 3, 2);

const char* const foods[] = {"Milk", "Pizza", "Tomato"};
const int spinachDays[] = {4, 2, -1};
const byte foodCount = sizeof(foods) / sizeof(foods[0]);
const byte spinachCount = sizeof(spinachDays) / sizeof(spinachDays[0]);
const byte customOption = foodCount;
const byte inventoryOption = customOption + 1;
const byte clockOption = inventoryOption + 1;
const byte quickDays[] = {0, 1, 3, 7};
const char* const quickLabels[] = {"Today", "Tomorrow", "In 3 days", "In 1 week"};
const byte quickCount = sizeof(quickDays);
const byte originalCapacity = 10;
const byte capacity = originalCapacity + spinachCount;
const byte nameLimit = 16;
const int inventoryAddress = 32;
const uint16_t lastDate = 36525; // December 31, 2099
const uint16_t spinachDateBase = 0xFF00;
const byte spinachClockMarker = 0xA5;

const byte spaceOption = 26;
const byte eraseOption = 27;
const byte nextOption = 28;
const unsigned long debounceTime = 30;
const unsigned long holdTime = 700;

enum Page {
  MENU, INVENTORY, FOOD_NAME, EXPIRY, YEAR_GROUP, YEAR, MONTH, DAY,
  SAVE, REMOVE, CLOCK_HOUR, CLOCK_MINUTE, CLOCK_SAVE
};
enum ButtonAction { NO_ACTION, TAP, HOLD };

// Keep the same record layout and addresses as the keypad sketch.
struct Item {
  char name[nameLimit + 1];
  uint16_t date;
};

const int spinachClockAddress = inventoryAddress + capacity * sizeof(Item);
const int spinachMarkerAddress = spinachClockAddress + sizeof(uint16_t);

Item items[capacity];
byte visibleSlots[capacity];
byte itemCount = 0;
byte removeSlot = 0;
Page page = MENU;
int selection = -1;
int filteredKnob = 0;

char foodName[nameLimit + 1] = {};
byte nameLength = 0;
bool addingCustom = false;
bool editingClock = false;
bool pickedQuickDate = false;
uint16_t expiryBase = 0;
uint16_t draftExpiry = 0;
byte decade = 0;
unsigned draftYear = 2000;
byte draftMonth = 1;
byte draftDay = 1;
byte draftHour = 0;
byte draftMinute = 0;

uint16_t today = 0;
uint16_t spinachClockDate = 0;
unsigned currentYear = 0;
unsigned long lastClockCheck = 0;

bool lastButtonReading = HIGH;
bool stableButton = HIGH;
bool holdHandled = false;
unsigned long buttonChangedAt = 0;
unsigned long pressedAt = 0;

char topRow[17];
char bottomRow[17];
const char* screenMode = "menu";
unsigned long lastFrame = 0;
unsigned long messageStartedAt = 0;
bool showingMessage = false;

byte daysInMonth(unsigned year, byte month) {
  const byte monthDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return monthDays[month - 1] + (month == 2 && year % 4 == 0);
}

uint16_t dateNumber(unsigned year, byte month, byte day) {
  unsigned years = year - 2000;
  uint16_t date = years * 365U + (years + 3) / 4 + day;
  for (byte previous = 1; previous < month; previous++) {
    date += daysInMonth(year, previous);
  }
  return date;
}

void formatDate(uint16_t date, char* output) {
  unsigned year = 2000;
  while (date > 365 + (year % 4 == 0)) {
    date -= 365 + (year % 4 == 0);
    year++;
  }
  byte month = 1;
  while (date > daysInMonth(year, month)) {
    date -= daysInMonth(year, month);
    month++;
  }
  snprintf(output, 17, "%02u/%02u/%04u", (unsigned)month, (unsigned)date, year);
}

int itemAddress(byte slot) {
  return inventoryAddress + slot * sizeof(Item);
}

void writeItem(byte slot) {
  int address = itemAddress(slot);
  const byte* bytes = reinterpret_cast<const byte*>(&items[slot]);
  // Publish the first letter last. Until then a slot stays empty or uninitialized.
  for (byte offset = 1; offset < sizeof(Item); offset++) {
    EEPROM.update(address + offset, bytes[offset]);
  }
  EEPROM.update(address, bytes[0]);
}

bool isSpinachDate(uint16_t date) {
  return date >= spinachDateBase && date < spinachDateBase + spinachCount;
}

void setToday(uint16_t date, unsigned year) {
  today = date;
  currentYear = year;
  if (!spinachClockDate) {
    spinachClockDate = date;
    EEPROM.update(spinachMarkerAddress, 0);
    EEPROM.update(spinachClockAddress, static_cast<byte>(date));
    EEPROM.update(spinachClockAddress + 1, static_cast<byte>(date >> 8));
    EEPROM.update(spinachMarkerAddress, spinachClockMarker);
  }
}

void updateVisibleSlots() {
  itemCount = 0;
  for (byte slot = 0; slot < capacity; slot++) {
    if (items[slot].name[0]) visibleSlots[itemCount++] = slot;
  }
}

byte quickOptions() {
  byte choices = quickCount;
  while (choices && (unsigned long)expiryBase + quickDays[choices - 1] > lastDate) choices--;
  return choices + 1; // Include Pick a date.
}

byte optionCount() {
  switch (page) {
    case MENU: return inventoryOption + 1 + hasClock;
    case INVENTORY: return itemCount ? itemCount : 1;
    case FOOD_NAME: return nextOption + 1;
    case EXPIRY: return quickOptions();
    case YEAR_GROUP: return currentYear ? 11 : 10;
    case YEAR: return 10;
    case MONTH: return 12;
    case DAY: return daysInMonth(draftYear, draftMonth);
    case CLOCK_HOUR: return 24;
    case CLOCK_MINUTE: return 12;
    default: return 1;
  }
}

int readOption() {
  int count = optionCount();
  int value = filteredKnob / 8;
  const int deadband = 5;
  if (selection >= 0) {
    int lower = (selection * 1024 + count - 1) / count;
    int upper = ((selection + 1) * 1024 + count - 1) / count;
    if (value >= lower - deadband && value < upper + deadband) return selection;
  }
  return value * count / 1024;
}

void openPage(Page nextPage) {
  page = nextPage;
  selection = -1;
  selection = readOption();
}

ButtonAction readButton(unsigned long now) {
  bool reading = digitalRead(buttonPin);
  if (reading != lastButtonReading) {
    lastButtonReading = reading;
    buttonChangedAt = now;
  }
  if (reading != stableButton && now - buttonChangedAt >= debounceTime) {
    stableButton = reading;
    if (stableButton == LOW) {
      pressedAt = buttonChangedAt;
      holdHandled = false;
    } else if (!holdHandled) {
      return buttonChangedAt - pressedAt >= holdTime ? HOLD : TAP;
    }
  }
  if (reading == LOW && stableButton == LOW && !holdHandled && now - pressedAt >= holdTime) {
    holdHandled = true;
    return HOLD;
  }
  return NO_ACTION;
}

void sendScreen() {
  lastFrame = millis();
  if (!Serial) return;
  Serial.print(F("TRACKER|"));
  Serial.print(topRow);
  Serial.print('|');
  Serial.print(bottomRow);
  Serial.print('|');
  Serial.println(screenMode);
}

void showScreen() {
  char row[17];
  screen.setCursor(0, 0);
  snprintf(row, sizeof(row), "%-16s", topRow);
  screen.print(row);
  screen.setCursor(0, 1);
  snprintf(row, sizeof(row), "%-16s", bottomRow);
  screen.print(row);
  sendScreen();
}

void setIndicator(byte red, byte green) {
  analogWrite(redPin, red);
  analogWrite(greenPin, green);
}

void clearIndicator() {
  setIndicator(0, 0);
}

const char* expiryStatus(long days) {
  if (days < 0) {
    setIndicator(255, 0);
    return "PAST";
  }
  if (days <= 3) {
    setIndicator(255, 255);
    return "SOON";
  }
  setIndicator(0, 255);
  return "OK";
}

void showMenu() {
  screenMode = "menu";
  if (selection == inventoryOption) strcpy(topRow, "View all items");
  else if (selection == clockOption) strcpy(topRow, "Set clock");
  else if (selection == customOption) strcpy(topRow, "Add custom food");
  else snprintf(topRow, sizeof(topRow), "Add %s", foods[selection]);
  strcpy(bottomRow, "Turn / Tap");
}

void showItemExpiry(uint16_t date) {
  if (isSpinachDate(date)) {
    long days = spinachDays[date - spinachDateBase];
    long expiry = (long)spinachClockDate + days;
    // Before the clock is set, show the starting days left instead of a calendar date.
    if (!spinachClockDate || expiry < 1 || expiry > lastDate) {
      if (spinachClockDate && today) days = expiry - today;
      snprintf(bottomRow, sizeof(bottomRow), "%ldd %s", days, expiryStatus(days));
      return;
    }
    date = expiry;
  }
  formatDate(date, bottomRow);
  if (today) {
    strcat(bottomRow, " ");
    strcat(bottomRow, expiryStatus((long)date - today));
  }
}

void showInventory() {
  if (page == REMOVE) {
    screenMode = "remove";
    strcpy(topRow, "Remove item?");
    strcpy(bottomRow, "Tap yes, hold no");
  } else if (itemCount == 0) {
    screenMode = "empty";
    strcpy(topRow, "Inventory empty");
    strcpy(bottomRow, "Hold to go back");
  } else {
    screenMode = "inventory";
    const Item& item = items[visibleSlots[selection]];
    strcpy(topRow, item.name);
    showItemExpiry(item.date);
  }
}

void showName() {
  screenMode = "name";
  strcpy(topRow, nameLength ? foodName : "Custom food name");
  if (selection == nextOption) strcpy(bottomRow, nameLength ? "Tap: Next" : "Add a letter");
  else if (selection == eraseOption) strcpy(bottomRow, "Tap: Erase");
  else if (nameLength == nameLimit) strcpy(bottomRow, "Name full (16)");
  else if (selection == spaceOption) strcpy(bottomRow, "Tap: Space");
  else snprintf(bottomRow, sizeof(bottomRow), "Tap: %c", 'A' + selection);
}

void showDate() {
  screenMode = "date";
  switch (page) {
    case EXPIRY:
      strcpy(topRow, "Choose expiry");
      strcpy(bottomRow, selection == quickOptions() - 1 ? "Pick a date" : quickLabels[selection]);
      break;
    case YEAR_GROUP:
      strcpy(topRow, editingClock ? "Clock year" : "Expiry year");
      if (currentYear && selection == 0) {
        snprintf(bottomRow, sizeof(bottomRow), "Tap: %u", currentYear);
      } else {
        unsigned group = selection - (currentYear ? 1 : 0);
        snprintf(bottomRow, sizeof(bottomRow), "Tap: %us", 2000 + group * 10);
      }
      break;
    case YEAR:
      strcpy(topRow, editingClock ? "Clock year" : "Expiry year");
      snprintf(bottomRow, sizeof(bottomRow), "Tap: %u", 2000U + decade * 10 + selection);
      break;
    case MONTH:
      strcpy(topRow, editingClock ? "Clock month" : "Expiry month");
      snprintf(bottomRow, sizeof(bottomRow), "Tap: %02u / %u", (unsigned)selection + 1, draftYear);
      break;
    case DAY:
      strcpy(topRow, editingClock ? "Clock day" : "Expiry day");
      snprintf(bottomRow, sizeof(bottomRow), "Tap: %02u/%02u", (unsigned)draftMonth, (unsigned)selection + 1);
      break;
    case SAVE:
      screenMode = "save";
      formatDate(draftExpiry, topRow);
      strcpy(bottomRow, "Tap to save");
      break;
    case CLOCK_HOUR:
      strcpy(topRow, "Clock hour (24h)");
      snprintf(bottomRow, sizeof(bottomRow), "Tap: %02u:__", (unsigned)selection);
      break;
    case CLOCK_MINUTE:
      strcpy(topRow, "Clock minutes");
      snprintf(bottomRow, sizeof(bottomRow), "Tap: %02u:%02u", (unsigned)draftHour, (unsigned)selection * 5);
      break;
    case CLOCK_SAVE:
      screenMode = "save";
      formatDate(dateNumber(draftYear, draftMonth, draftDay), topRow);
      snprintf(bottomRow, sizeof(bottomRow), "Tap save %02u:%02u", (unsigned)draftHour, (unsigned)draftMinute);
      break;
    default:
      break;
  }
}

void showPage() {
  clearIndicator();
  switch (page) {
    case MENU: showMenu(); break;
    case INVENTORY:
    case REMOVE: showInventory(); break;
    case FOOD_NAME: showName(); break;
    default: showDate(); break;
  }
  showScreen();
}

void showMessage(const char* heading, const char* detail, unsigned long now) {
  strcpy(topRow, heading);
  strcpy(bottomRow, detail);
  screenMode = "message";
  clearIndicator();
  messageStartedAt = now;
  showingMessage = true;
  showScreen();
}

void beginExpiry() {
  expiryBase = today;
  pickedQuickDate = false;
  openPage(expiryBase ? EXPIRY : YEAR_GROUP);
}

void chooseMenuItem(unsigned long now) {
  editingClock = selection == clockOption;
  if (selection == inventoryOption) {
    openPage(INVENTORY);
  } else if (editingClock) {
    openPage(YEAR_GROUP);
  } else if (itemCount == capacity) {
    showMessage("Inventory full", "Remove an item", now);
  } else if (selection == customOption) {
    addingCustom = true;
    nameLength = 0;
    foodName[0] = '\0';
    openPage(FOOD_NAME);
  } else {
    addingCustom = false;
    strcpy(foodName, foods[selection]);
    beginExpiry();
  }
}

void editName() {
  if (selection == nextOption) {
    while (nameLength && foodName[nameLength - 1] == ' ') foodName[--nameLength] = '\0';
    if (nameLength) beginExpiry();
  } else if (selection == eraseOption) {
    if (nameLength) foodName[--nameLength] = '\0';
  } else if (nameLength < nameLimit) {
    if (selection == spaceOption && (!nameLength || foodName[nameLength - 1] == ' ')) return;
    foodName[nameLength++] = selection == spaceOption ? ' ' : 'A' + selection;
    foodName[nameLength] = '\0';
  }
}

void saveItem(unsigned long now) {
  // The form can only be opened when a slot is available.
  byte slot = 0;
  while (items[slot].name[0]) slot++;
  Item& item = items[slot];
  strcpy(item.name, foodName);
  item.date = draftExpiry;

  EEPROM.update(itemAddress(slot), 0);
  writeItem(slot);

  updateVisibleSlots();
  openPage(MENU);
  char dateLabel[17];
  formatDate(item.date, dateLabel);
  showMessage("Food saved", dateLabel, now);
}

void saveClock(unsigned long now) {
#if defined(ARDUINO_ARCH_RENESAS_UNO)
  uint16_t date = dateNumber(draftYear, draftMonth, draftDay);
  // January 1, 2000 was Saturday (6). Sunday is 0.
  DayOfWeek weekday = static_cast<DayOfWeek>((date + 5U) % 7U);
  RTCTime time(draftDay, static_cast<Month>(draftMonth - 1), draftYear,
               draftHour, draftMinute, 0, weekday, SaveLight::SAVING_TIME_INACTIVE);
  if (!clockStarted || !RTC.setTime(time)) {
    showMessage("Clock not set", "Tap to retry", now);
    return;
  }
  setToday(date, draftYear);
  openPage(MENU);
  showMessage("Clock set", "Turn / Tap", now);
#endif
}

void handleTap(unsigned long now) {
  switch (page) {
    case MENU: chooseMenuItem(now); break;
    case INVENTORY:
      if (itemCount) {
        removeSlot = visibleSlots[selection];
        openPage(REMOVE);
      }
      break;
    case REMOVE:
      EEPROM.update(itemAddress(removeSlot), 0);
      items[removeSlot].name[0] = '\0';
      updateVisibleSlots();
      openPage(INVENTORY);
      showMessage("Food removed", "Inventory", now);
      break;
    case FOOD_NAME: editName(); break;
    case EXPIRY:
      pickedQuickDate = selection < quickOptions() - 1;
      if (pickedQuickDate) {
        draftExpiry = expiryBase + quickDays[selection];
        openPage(SAVE);
      } else {
        openPage(YEAR_GROUP);
      }
      break;
    case YEAR_GROUP:
      if (currentYear && selection == 0) {
        draftYear = currentYear;
        openPage(MONTH);
      } else {
        decade = selection - (currentYear ? 1 : 0);
        openPage(YEAR);
      }
      break;
    case YEAR:
      draftYear = 2000U + decade * 10 + selection;
      openPage(MONTH);
      break;
    case MONTH:
      draftMonth = selection + 1;
      openPage(DAY);
      break;
    case DAY:
      draftDay = selection + 1;
      if (editingClock) {
        openPage(CLOCK_HOUR);
      } else {
        draftExpiry = dateNumber(draftYear, draftMonth, draftDay);
        openPage(SAVE);
      }
      break;
    case SAVE: saveItem(now); break;
    case CLOCK_HOUR:
      draftHour = selection;
      openPage(CLOCK_MINUTE);
      break;
    case CLOCK_MINUTE:
      draftMinute = selection * 5;
      openPage(CLOCK_SAVE);
      break;
    case CLOCK_SAVE: saveClock(now); break;
  }
}

void handleHold() {
  switch (page) {
    case DAY: openPage(MONTH); break;
    case SAVE: openPage(pickedQuickDate ? EXPIRY : DAY); break;
    case CLOCK_SAVE: openPage(CLOCK_MINUTE); break;
    case CLOCK_MINUTE: openPage(CLOCK_HOUR); break;
    case CLOCK_HOUR: openPage(DAY); break;
    case MONTH:
    case YEAR: openPage(YEAR_GROUP); break;
    case YEAR_GROUP:
      if (!editingClock && expiryBase) {
        openPage(EXPIRY);
        break;
      }
      openPage(!editingClock && addingCustom ? FOOD_NAME : MENU);
      break;
    case EXPIRY: openPage(addingCustom ? FOOD_NAME : MENU); break;
    case REMOVE: openPage(INVENTORY); break;
    default: openPage(MENU); break;
  }
}

void refreshClock() {
#if defined(ARDUINO_ARCH_RENESAS_UNO)
  RTCTime time;
  if (!clockStarted || !RTC.isRunning() || !RTC.getTime(time)) return;
  unsigned year = time.getYear();
  byte month = Month2int(time.getMonth());
  byte day = time.getDayOfMonth();
  if (year < 2000 || year > 2099 || month < 1 || month > 12 ||
      day < 1 || day > daysInMonth(year, month)) return;

  uint16_t date = dateNumber(year, month, day);
  if (date == today) return;
  bool yearChanged = year != currentYear;
  setToday(date, year);
  if (page == YEAR_GROUP && yearChanged) openPage(YEAR_GROUP);
  if (!showingMessage && (page == INVENTORY || (page == YEAR_GROUP && yearChanged))) showPage();
#endif
}

void setup() {
  pinMode(buttonPin, INPUT_PULLUP);
  pinMode(redPin, OUTPUT);
  pinMode(greenPin, OUTPUT);
  lastButtonReading = stableButton = digitalRead(buttonPin);
  holdHandled = true;
  filteredKnob = analogRead(knobPin) * 8;
  screen.begin(16, 2);
  Serial.begin(9600);

  if (EEPROM.read(spinachMarkerAddress) == spinachClockMarker) {
    uint16_t date = EEPROM.read(spinachClockAddress);
    date |= (uint16_t)EEPROM.read(spinachClockAddress + 1) << 8;
    if (date <= lastDate) spinachClockDate = date;
  }
  for (byte slot = 0; slot < capacity; slot++) {
    Item& item = items[slot];
    EEPROM.get(itemAddress(slot), item);
    item.name[nameLimit] = '\0';
    if (slot >= originalCapacity && (byte)item.name[0] == 0xFF) {
      // Only initialize erased slots. A removed entry stays removed.
      strcpy(item.name, "Spinach");
      item.date = spinachDateBase + slot - originalCapacity;
      writeItem(slot);
    } else if ((byte)item.name[0] == 0xFF || !item.date ||
               (item.date > lastDate && !isSpinachDate(item.date))) {
      item.name[0] = '\0';
    }
  }
  updateVisibleSlots();
#if defined(ARDUINO_ARCH_RENESAS_UNO)
  clockStarted = RTC.begin();
  refreshClock();
#endif
  openPage(MENU);
  showPage();
}

void loop() {
  unsigned long now = millis();
  if (hasClock && now - lastClockCheck >= 1000) {
    lastClockCheck = now;
    refreshClock();
  }
  ButtonAction action = readButton(now);

  if (showingMessage && now - messageStartedAt >= 1400) {
    showingMessage = false;
    showPage();
  }
  if (action != NO_ACTION) {
    if (!showingMessage) {
      if (action == TAP) handleTap(now);
      else handleHold();
      if (!showingMessage) showPage();
    }
  } else if (lastButtonReading == HIGH && stableButton == HIGH) {
    // Smooth the knob without letting a press change the displayed selection.
    filteredKnob = (filteredKnob * 3 + analogRead(knobPin) * 8 + 2) / 4;
    int next = readOption();
    if (next != selection) {
      selection = next;
      showingMessage = false;
      showPage();
    }
  }
  if (millis() - lastFrame >= 1000) sendScreen();
}
