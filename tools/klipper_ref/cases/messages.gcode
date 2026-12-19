; G-code responses: compare.py cases/messages.cfg cases/messages.gcode
STATUS
SHOW_DISPLAY
M117 Hello world
SHOW_DISPLAY
M117 1.5 mm/s
SHOW_DISPLAY
M117
SHOW_DISPLAY
SET_DISPLAY_TEXT MSG="from set display text"
SHOW_DISPLAY
SET_DISPLAY_TEXT
SHOW_DISPLAY
M73 P42
SHOW_DISPLAY
M73 P150
SHOW_DISPLAY
M118 Hello from M118
M118 1.5 numbers first
RESPOND MSG="hello respond"
RESPOND TYPE=command MSG="as command"
RESPOND TYPE=error MSG="as error"
RESPOND TYPE=echo_no_space MSG="no space"
RESPOND PREFIX=pfx MSG="custom prefix"
RESPOND
ECHO MSG="echo this"
M110 N5
FOO_UNKNOWN
