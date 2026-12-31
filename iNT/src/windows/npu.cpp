// SPDX-License-Identifier: GPL-3.0-or-later
// Only this optional DLL links OpenVINO. No runtime dependency for normal launches.
#include "../runtime/npu.hpp"
#include <openvino/c/openvino.h>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace {
void check(ov_status_e status) {
    if (status == OK) return;
    const char* detail = ov_get_last_err_msg();
    throw std::runtime_error(detail && *detail ? detail : ov_get_error_info(status));
}

struct Model : iuwp::NpuSession {
    ov_core_t* core = nullptr;
    ov_model_t* graph = nullptr;
    ov_compiled_model_t* compiled = nullptr;
    ov_infer_request_t* request = nullptr;
    ov_tensor_t *source = nullptr, *result = nullptr;

    ~Model() {
        if (result) ov_tensor_free(result);
        if (source) ov_tensor_free(source);
        if (request) ov_infer_request_free(request);
        if (compiled) ov_compiled_model_free(compiled);
        if (graph) ov_model_free(graph);
        if (core) ov_core_free(core);
    }

    static void* buffer(ov_tensor_t* tensor, uint32_t& bytes) {
        ov_element_type_e type;
        size_t size;
        check(ov_tensor_get_element_type(tensor, &type));
        check(ov_tensor_get_byte_size(tensor, &size));
        if (type != F32 || !size || size > maxBytes)
            throw std::runtime_error("expected nonempty float32 tensors up to 64 MiB each");
        void* data = nullptr;
        check(ov_tensor_data(tensor, &data));
        if (!data) throw std::runtime_error("NPU tensor is not host accessible");
        bytes = uint32_t(size);
        return data;
    }

    void load(const wchar_t* path) {
        check(ov_core_create(&core));
        check(ov_core_read_model_unicode(core, path, nullptr, &graph));
        size_t inputs, outputs;
        check(ov_model_inputs_size(graph, &inputs));
        check(ov_model_outputs_size(graph, &outputs));
        if (inputs != 1 || outputs != 1 || ov_model_is_dynamic(graph))
            throw std::runtime_error("expected a static model with one input and one output");
        check(ov_core_compile_model(core, graph, "NPU", 0, &compiled));
        check(ov_compiled_model_create_infer_request(compiled, &request));
        check(ov_infer_request_get_input_tensor(request, &source));
        check(ov_infer_request_get_output_tensor(request, &result));
        input = buffer(source, sizes.inputBytes);
        output = buffer(result, sizes.outputBytes);
        infer = [](NpuSession* s) {
            auto status = ov_infer_request_infer(static_cast<Model*>(s)->request);
            if (status != OK) std::fprintf(stderr, "NPU inference failed: %s\n", ov_get_error_info(status));
            return status == OK;
        };
        release = [](NpuSession* s) { delete static_cast<Model*>(s); };
        char* devices = nullptr;
        check(ov_compiled_model_get_property(compiled, "EXECUTION_DEVICES", &devices));
        std::unique_ptr<const char, decltype(&ov_free)> owner(devices, ov_free);
        char* name = nullptr;
        check(ov_core_get_property(core, "NPU", "FULL_DEVICE_NAME", &name));
        std::fprintf(stderr, "NPU device=%s name=%s input_bytes=%u output_bytes=%u\n",
                     devices, name, sizes.inputBytes, sizes.outputBytes);
        ov_free(name);
    }
};
}

extern "C" __declspec(dllexport) iuwp::NpuSession* iuwp_npu_open_v1(const wchar_t* path) {
    try {
        auto model = std::make_unique<Model>();
        model->load(path);
        return model.release();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "NPU: %s\n", e.what());
        return nullptr;
    }
}
