# This is used by ctest after test discovery occurred
set_tests_properties(${TestIndiserverSingleDriver_TESTS} PROPERTIES
    TIMEOUT 5
)

set_tests_properties(${TestIndiClient_TESTS} PROPERTIES
    TIMEOUT 5
)

# These wait for connection attempts to a remote server to time out and to be repeated
foreach(test IN ITEMS
        IndiserverSingleDriver.UnansweredRemoteDriverDoesNotBlockServer
        IndiserverSingleDriver.MessagesForRemoteDriverAreSentOnceConnected
        IndiserverSingleDriver.RemoteDriverIsConnectedOnceItsServerAppears
        IndiserverSingleDriver.UnreachableRemoteDriverIsGivenUpAfterMaximumRestarts
        IndiserverSingleDriver.StoppedRemoteDriverIsNotTriedAgain)
    list(FIND TestIndiserverSingleDriver_TESTS "${test}" found)
    if(found GREATER -1)
        set_tests_properties(${test} PROPERTIES TIMEOUT 60)
    endif()
endforeach()
