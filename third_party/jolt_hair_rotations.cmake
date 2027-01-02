# Run in Jolt's source: its hair blends rotations without taking the shorter way round. q and -q are one rotation, and which
# of them a root's triangle gives changes as the head turns, at which a strand swings right round, or stays flipped over.
function(patch file from to)
    file(READ "${file}" text)
    string(FIND "${text}" "${to}" done)
    if(NOT done EQUAL -1)
        return()
    endif()
    string(FIND "${text}" "${from}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "${file} is not the version this patch is for.")
    endif()
    string(REPLACE "${from}" "${to}" text "${text}")
    file(WRITE "${file}" "${text}")
endfunction()

patch(Jolt/Shaders/HairApplyGlobalPose.h
    "	// LERP between simulated position and skinned position"
    "	if (dot(in_rotation, ioPos.mRotation) < 0.0f)
		in_rotation = -1.0f * in_rotation;

	// LERP between simulated position and skinned position")
patch(Jolt/Shaders/HairUpdateRoots.hlsl
    "	pos.mPosition = pos.mPosition * inv_fraction"
    "	if (dot(pos.mRotation, target_pos.mRotation) < 0.0f)
		target_pos.mRotation = -1.0f * target_pos.mRotation;
	pos.mPosition = pos.mPosition * inv_fraction")
patch(Jolt/Shaders/HairUpdateRoots.hlsl
    "	transf.mPosition = transf.mPosition * inv_fraction"
    "	if (dot(transf.mRotation, target_transf.mRotation) < 0.0f)
		target_transf.mRotation = -1.0f * target_transf.mRotation;
	transf.mPosition = transf.mPosition * inv_fraction")
