# Runs the REPL with SCRIPT on stdin and checks its output for the lines below.
execute_process(COMMAND ${REPL} INPUT_FILE ${SCRIPT} OUTPUT_VARIABLE out RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "bptree_repl exited with ${rc}:\n${out}")
endif()
foreach(expected
        "inserted"
        "exists, kept"
        "50"
        "not found"
        "inserted 300, 301 keys"
        "5 50\n6 0\n7 0\n(3 keys)"
        "305 0\n304 0\n... 14 more\n(16 keys)"
        "erased"
        "ok: 300 keys, height 3"
        "error: unknown command 'frobnicate'"
        "error: 'five' is not a number"
        "empty tree, split append, merge eager"
        "fill avg 9"
        "inserted 0, 1 keys"
        "(0 keys)")
    string(FIND "${out}" "${expected}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "expected '${expected}' in the REPL output:\n${out}")
    endif()
endforeach()
