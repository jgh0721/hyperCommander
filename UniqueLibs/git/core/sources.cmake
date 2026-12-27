target_sources(hc_git PRIVATE
    core/gitTypes.cpp core/gitTypes.hpp core/gitInternal.hpp
    core/gitProgram.cpp core/gitProgram.hpp
    core/gitProcess.cpp core/gitProcess.hpp core/gitBatch.hpp
    core/gitLocation.cpp core/gitLocation.hpp
    core/gitRegistry.cpp core/gitRegistry.hpp
    core/gitRepository.cpp core/gitRepository.hpp core/gitState.hpp
    core/gitCandidate.cpp core/gitObjects.cpp core/gitChanges.cpp
    core/gitProvider.cpp core/gitProvider.hpp
)
