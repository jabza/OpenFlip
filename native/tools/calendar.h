// The grid of a month, for the screen and its test.
#pragma once
// Where a day stands among the weeks of its month. Column 0 is Monday.
struct place { int column, row, rows; };
struct place calendar_place(int day);
