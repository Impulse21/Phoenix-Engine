add_executable(PhxTest_IOQueue
    "IOQueueSmokeTests.cpp"
)

phx_add_app(PhxTest_IOQueue)

# Needs a GPU and a display.
add_executable(PhxTest_IOQueueGpu
    "IOQueueGpuSmokeTests.cpp"
)

phx_add_app(PhxTest_IOQueueGpu)
