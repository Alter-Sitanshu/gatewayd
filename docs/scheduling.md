Should my config own the scheduler ?
scheduler has the runtime state/variable backend -> load mapping
i think this fits cause at building stage it is initialised to zero load
the scheduler should prioritise the weight (good) then check for the load (bad)

added smooth weighted round robin, smooth weighted leastconns, iphash