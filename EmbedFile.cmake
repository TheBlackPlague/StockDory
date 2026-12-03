function (EmbedFile FILE HEADER VAR)
    set(EmbedFileContent "
#ifndef EMBED_FILE_${VAR}_H
#define EMBED_FILE_${VAR}_H

constexpr unsigned char _${VAR}Data[] = {
    #embed \"${FILE}\"
}\;

#endif // EMBED_FILE_${VAR}_H
    ")

    file(WRITE ${HEADER} ${EmbedFileContent})
endfunction ()