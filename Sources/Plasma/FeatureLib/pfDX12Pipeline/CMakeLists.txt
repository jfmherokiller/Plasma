set(pfDX12Pipeline_SOURCES
    plDX12Device.cpp
    plDX12DeviceRefs.cpp
    plDX12Enumerate.cpp
    plDX12Pipeline.cpp
    plDX12PlateManager.cpp
)

set(pfDX12Pipeline_HEADERS
    plDX12Device.h
    plDX12DeviceRef.h
    plDX12Pipeline.h
    plDX12PlateManager.h
    pfDX12PipelineCreatable.h
)

plasma_library(pfDX12Pipeline
    FOLDER FeatureLib
    SOURCES ${pfDX12Pipeline_SOURCES} ${pfDX12Pipeline_HEADERS}
)
target_link_libraries(pfDX12Pipeline
    PUBLIC
        CoreLib
        pnNucleusInc
        plPipeline
    PRIVATE
        plStatusLog
        pfDisplayHelpers
        d3d12
        dxgi
        dxguid
    INTERFACE
        pnFactory
)

source_group("Source Files" FILES ${pfDX12Pipeline_SOURCES})
source_group("Header Files" FILES ${pfDX12Pipeline_HEADERS})
