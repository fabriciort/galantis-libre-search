# The "texts" test: what a person reads is in the template, translated and never
# written directly in the interface. The "translations" test checks the syntax,
# the plurals and the {name} variables of each catalog.
#
# cmake -DSOURCE=<repository> -DWORK=<empty folder> -DTOOLKIT=<CutefishToolkit_DIR>
#       -DXGETTEXT=.. -DMSGMERGE=.. -DMSGCMP=.. -P tests/check_texts.cmake
cmake_minimum_required(VERSION 3.20)
set(DOMAIN search)
# Complete in every version. The others may lack texts, which stay in English.
set(COMPLETE pt_BR)

set(problems "")

# The strings of the code today, taken out the same way as update-translations.
file(REMOVE_RECURSE ${WORK})
file(COPY ${SOURCE}/src ${SOURCE}/po ${SOURCE}/packaging DESTINATION ${WORK})
file(REMOVE ${WORK}/po/${DOMAIN}.pot)
string(REPLACE "," "|" desktop_files "${DESKTOP_FILES}")
execute_process(
    COMMAND ${CMAKE_COMMAND} -DDOMAIN=${DOMAIN} -DSOURCE_DIRECTORY=${WORK} -DSOURCES=src
            -DDESKTOP_FILES=${desktop_files} -DXGETTEXT=${XGETTEXT} -DMSGMERGE=${MSGMERGE}
            -P ${TOOLKIT}/CutefishTranslationsUpdate.cmake
    WORKING_DIRECTORY ${WORK}
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The texts could not be extracted:\n${output}")
endif()

# In a catalog that is not up to date, the texts missing are untranslated too.
set(current ${WORK}/po/${DOMAIN}.pot)
execute_process(COMMAND ${MSGCMP} --use-untranslated ${SOURCE}/po/${DOMAIN}.pot ${current}
    RESULT_VARIABLE result ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    string(APPEND problems "\npo/${DOMAIN}.pot is out of date. Run: cmake --build build --target update-translations\n${output}")
endif()
file(GLOB catalogs ${SOURCE}/po/*.po)
foreach(catalog ${catalogs})
    get_filename_component(language ${catalog} NAME_WE)
    execute_process(COMMAND ${MSGCMP} ${catalog} ${current} RESULT_VARIABLE result ERROR_VARIABLE output)
    if(result EQUAL 0)
        continue()
    endif()
    if(language IN_LIST COMPLETE)
        string(APPEND problems "\npo/${language}.po has texts without a translation, or to be reviewed (fuzzy):\n${output}")
    else()
        message(STATUS "po/${language}.po is not complete; what is missing stays in English")
    endif()
endforeach()

# Texts written directly in a call that shows them, or put together in pieces.
set(literal "\"[^\"]*[a-z][a-z]")
set(shows "(setText|setTitle|setPlaceholder|setDescription|setToolTip|setAccessibleName|addChild<[A-Za-z:]+>)\\(")
set(fields "[.>](title|subtitle|detail|description|message|label) \\+?= ")
file(GLOB_RECURSE files RELATIVE ${SOURCE} ${SOURCE}/src/*.cpp ${SOURCE}/src/*.h)
foreach(file ${files})
    file(READ ${SOURCE}/${file} text)
    # One line per element, whatever characters it has.
    string(REPLACE ";" "," text "${text}")
    string(REPLACE "[" "(" text "${text}")
    string(REPLACE "]" ")" text "${text}")
    string(REPLACE "\\\"" "'" text "${text}")
    string(REPLACE "\n" ";" text "${text}")
    set(number 0)
    foreach(line IN LISTS text)
        math(EXPR number "${number} + 1")
        # The names of keys are the same in every language.
        string(REGEX REPLACE "\"(Ctrl|Alt|Super|Shift)\\+" "\"" line "${line}")
        if(line MATCHES "${shows}${literal}" OR line MATCHES "${fields}${literal}" OR line MATCHES "tr\\(\"[^\"]*\"\\) \\+ tr\\(")
            string(STRIP "${line}" line)
            string(APPEND problems "\n${file}:${number}: use tr(), in a whole sentence: ${line}")
        endif()
    endforeach()
endforeach()

if(problems)
    message(FATAL_ERROR "${problems}")
endif()
message(STATUS "Every text is translated")
