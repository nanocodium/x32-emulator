#pragma once

namespace x32::win {

/** `supervise --parent PID -- program args...`: runs the program, and ends it when this process or PID goes away. */
int supervise(int argc, char** argv);

/** 1 ms timers, also while the game window hides this process from Windows' point of view. */
void realtime_process();

} // namespace x32::win
