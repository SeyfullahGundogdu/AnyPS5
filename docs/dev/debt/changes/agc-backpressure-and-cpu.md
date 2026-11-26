# libSceAgcDriver

## add Functional

- [Submission back-pressure](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Queues/Submission.cpp) (libSceAgcDriver) - a title submission waits while the title is `APS5_SUBMIT_AHEAD` (12) or more submissions ahead of the oldest submission graphics queue 0 has not finished, unlike a console. The queues run far behind a console GPU, and PPSA01342 refills a compute buffer's descriptor table about 50 submissions after submitting it without reading its completion label, so queue 0x20 ran the buffer with a rewritten table (`runtime image / buffer descriptor is invalid`). The limit is a count chosen from that title, not the console's ring capacity, and counts only queue 0: limits of 20 or more crashed twice in about 56 runs. The wait ends when every queue is parked on a label only the title writes, or after 1 s. Closes when: the queues keep up with the title, or the limit follows a measured console ring capacity.
