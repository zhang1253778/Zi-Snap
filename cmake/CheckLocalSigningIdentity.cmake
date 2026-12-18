execute_process(
    COMMAND /usr/bin/security find-identity -v -p codesigning
    RESULT_VARIABLE identity_status
    OUTPUT_VARIABLE identities
)

if(NOT identity_status EQUAL 0 OR NOT identities MATCHES "\"ZiSnap Local Dev\"")
    message(FATAL_ERROR
        "ZiSnap Local Dev is not available as a valid code-signing identity. "
        "Make the certificate and private key available in the macOS keychain, then rebuild."
    )
endif()
