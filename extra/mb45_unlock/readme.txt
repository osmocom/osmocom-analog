How to unlock and program the MB45 / MB45 S
-------------------------------------------

You need a programming adapter. You can build one by soldering two DB 15
connectors (one male one female) back to back. The you have access to the
signals. The following pin numbers refer to the pin numers of the DB 15.


First, put you phone into service mode.

Use an 1k Ohm resistor (optionally for safety reson):

                                 +-------------- Pin 1 (GND)
                                 |
                               +---+
                               | 1 |
                               | k |
                               +---+
                                 |
                                 +-------------- Pin 12 (Test)


Second, you need to transmit on the RX line of the phone.

Use a standard optocoupler to connect an USB CP 210x device to the phone:

         +-----+  optocoupler (Example: SFH 620A-3)
3.3V ----| 100 |----+            +-------------- Pin 1 (GND)
         +-----+    |            | E
                  __|__        _/
                  \   /  ->    /|
                  _\ /_  ->    \
                    |           \
                    |            | C
OUT  ---------------+            +-------------- Pin 10 (RxD)

Whenever the CP 210x transmits a 0, current flows from 3.3V through the
limiting 100 Ohm resistor and the diode of the optocoupler back to the
output line of the CP 210x, which is pulled to ground in this case.

Note: The CP 210x device must have 3.3V TTL level. Do not use a device with
RS232 level shifter!

As a result, the RX signal (Pin 10) of the phone is pulled to ground.


Now set your serial port to 1200 baud 7e1. You can do that on linux with this
command:

$ stty -F /dev/ttyUSB0 1200 cs7 parenb -parodd -cstopb raw # 1200 baud, 7E1

Turn on your phone and it shows "MB45 Test" on the second line of the display.
If not, check your resistor for service mode.

Send the following command on the serial line:

$ printf "*X\r\n" > /dev/ttyUSB0

The display should also show 3 letters, starting with 'P' on the display. This
means that the serial command was received by the phone. If not, check
connection of the optocoupler again. You may use an oscilloscope to verify, if
RX is pulled to ground while sending this command.

Run the unlocker and replace the 'xx' with the two letters behind the 'P':

$ extra/mb45_unlock/mb45_unlock xx
Pxx => Qyyyy

You will get 'Q' plus 4 extra letters, shown here as yyyy.

Now send the 'Q' plus the 4 extra letter so the phone:

$ printf "*Qyyyy\r\n" > /dev/ttyUSB0

The display of the phone will show a new 'P' challenge, if the result was
incorrect. If it was correct, the phone shows no new 'P' challenge.

Finally just program the phone's number:

$ printf "*44xxxxxx\r\n" > /dev/ttyUSB0

'xxxxxx' must be replaced by the number. Note that the number must have a total
of 6 digits and must start with '7' or '8'.

