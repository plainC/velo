# ==============================================================================
# VELO CORE ENGINE GDB CONFIGURATION
# ==============================================================================

# 1. SUPPRESS DEBUGINFOD SYSTEM PROMPTS
# Skips the online debuginfo query completely. Change to 'on' if you want downloads.
set debuginfod enabled off

# 2. ENHANCE CLI READABILITY & LAYOUT
# Keeps the terminal history infinite so you can track complex scheduling logs
set history size unlimited
set history save on

# Displays raw pointer values cleanly in decimal or hex when inspecting elements
set print pretty on
set print array off

# 3. CONCURRENCY & THREAD WORKFLOW CONTROLS
# When an engine crash occurs, show precisely which background worker thread hit the fault
set print thread-events off

# Non-stop mode: Ensures that when you stop a thread to step through it,
# the other worker threads continue executing normally. Excellent for SPSC testing.
# (Un-comment the next two lines if you are tracing race conditions)
# set target-async on
# set non-stop on

# ==============================================================================
# CUSTOM VELO QUICK-MACROS
# ==============================================================================

define vstatus
    echo \n=== VELO ENGINE STATE CONTEXT ===\n
    print g_velo_ctx
    echo =================================\n
end
document vstatus
    Displays the current operational status context tracking flags for the Velo engine.
end

define vtask
    if $argc == 0
        echo Error: Please provide a pointer to a VeloTask object instance.\n
    else
        echo \n--- VeloTask Telemetry ---\n
        print *(VeloTask*)$arg0
        echo ------------------------\n
    end
end
document vtask
    Inspects and dumps the structural data variables of a VeloTask pointer.
    Usage: vtask <task_pointer>
end
