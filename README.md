# Smart Pantry

Smart Pantry is an Arduino prototype for tracking food expiration dates. Turn the knob to scroll through the menu and press the button to select an option. The prototype stores entries in EEPROM and uses a green, yellow, or red LED to show when an item is fresh, expiring soon, or past its date.

[Watch the prototype demo on Google Drive](https://drive.google.com/file/d/1yOqsubqmHry7jckzooKUKJPFoZERt_Is/view)

## Circuit diagram

![Smart Pantry circuit diagram](Circuit%20Diagram.png)

The original diagram shows the LCD, push button, and LED wiring. The firmware reads the menu knob on A0, a connection missing from the screenshot. Connect the potentiometer's center pin to A0 and its outer pins to 5 V and GND.

## Run the prototype

1. In Arduino IDE, install the LiquidCrystal library and open [FoodWasteReminder.ino](FoodWasteReminder/FoodWasteReminder.ino). Select your board and upload the sketch. The Uno R4 sketch uses the board's real-time clock for date comparisons.
2. View the menu on the 16×2 LCD, or open [LaptopDisplay.html](LaptopDisplay.html) in Chrome or Edge and connect to the Arduino over USB. Close Arduino Serial Monitor before connecting the laptop display.
