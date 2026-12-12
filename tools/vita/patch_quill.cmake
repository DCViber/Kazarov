set(_quill_vita_patch "${CMAKE_CURRENT_LIST_DIR}/patches/quill-vita.patch")

execute_process(
    COMMAND patch --batch --dry-run --forward -p1 -i "${_quill_vita_patch}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    RESULT_VARIABLE _quill_vita_forward_result
    OUTPUT_QUIET
    ERROR_QUIET)

if(_quill_vita_forward_result EQUAL 0)
    execute_process(
        COMMAND patch --batch --forward -p1 -i "${_quill_vita_patch}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        RESULT_VARIABLE _quill_vita_apply_result
        ERROR_VARIABLE _quill_vita_apply_error)
    if(NOT _quill_vita_apply_result EQUAL 0)
        message(FATAL_ERROR "Could not apply the Vita Quill patch: ${_quill_vita_apply_error}")
    endif()
else()
    execute_process(
        COMMAND patch --batch --dry-run --reverse -p1 -i "${_quill_vita_patch}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        RESULT_VARIABLE _quill_vita_reverse_result
        OUTPUT_QUIET
        ERROR_QUIET)
    if(NOT _quill_vita_reverse_result EQUAL 0)
        message(FATAL_ERROR "The Vita Quill patch no longer matches the fetched dependency")
    endif()
endif()
