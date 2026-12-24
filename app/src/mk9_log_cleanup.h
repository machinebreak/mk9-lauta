// mk9-lauta (2026-12-23, issue #33): the logs folder kept small. Every start writes a log of its own (logs/mk9_NNN.log)
// and a crash or a freeze its dump, and nothing ever took the old ones away. Now each start leaves the last ones
// (mk9_logs_keep, 20 of each kind; 5 dumps) and deletes the rest.

#pragma once

namespace mk9::log_cleanup {

// Once, at the start: on a thread of its own, some seconds later. Nothing when the log's file was named (the tests).
void Start();

}  // namespace mk9::log_cleanup
