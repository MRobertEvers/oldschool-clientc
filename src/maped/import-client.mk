# Import a chunk, the client half (package CI): the Import chunk panel
# (Edit > Import chunk...) and the agent API's import verbs. The planner and
# the wire codec are compiled into torirsmaped/torirs_maped.c (maped/import.mk).
MAPED_CLIENT_SRCS += editor/panels/edpanel_import.c agent/agent_verbs_import.c
