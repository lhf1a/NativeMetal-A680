// SPDX-License-Identifier: BSD-2-Clause-Patent
//! The Gen6 PSO cache is opt-in. It must not change the Gen7 device gate.
use metal_plan::{PipelineCacheKeyInput, PipelineKeyError};
use native_metal_schema::{ADRENO740_CHIP_ID, is_supported_adreno_chip};

#[test]
fn spx_key_identity_is_not_permission_to_use_gen7() {
    let mut key = PipelineCacheKeyInput {
        chip_id: ADRENO740_CHIP_ID,
        compiler_rev: "IR3".into(),
        shader_abi: 2,
        shader_content_hash: [1; 32],
        function_constants_hash: [2; 32],
        attachment_formats: vec![80],
        sample_count: 1,
        linked_function_hashes: vec![],
        missing_linked_functions: vec![],
        resource_layout_hash: [3; 32],
        specialization_hash: [4; 32],
        driver_feature_bits: 0,
    };
    let a740 = key.compute_digest().unwrap();
    key.chip_id = 0x0608_0001;
    assert!(!is_supported_adreno_chip(key.chip_id));
    if cfg!(feature = "spx-a680-key") {
        assert_ne!(a740, key.compute_digest().unwrap());
    } else {
        assert!(matches!(key.compute_digest(), Err(PipelineKeyError::WrongChipId(_))));
    }
    for chip in [0x0608_0000, 0x0608_0002] {
        key.chip_id = chip;
        assert_eq!(key.compute_digest(), Err(PipelineKeyError::WrongChipId(chip)));
    }
}
