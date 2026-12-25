#include "document_object.h"

#include <cmath>
#include <memory>
#include <utility>

#include "convert.h"
#include "edit.h"
#include "promise_worker.h"

namespace psdnative {

namespace {

struct Opened {
  RawPsd doc;
  Limits limits;
};

// Runs an edit; a PsdError becomes a JS Error with `code` and `layerPath`.
template <typename F>
Napi::Value guarded(Napi::Env env, const F& f) {
  try {
    return f();
  } catch (const Napi::Error&) {
    throw;
  } catch (...) {
    throw to_js_error(env, describe(std::current_exception()));
  }
}

double number(Napi::Env env, const Napi::Value& v, const char* name, double min, double max, bool whole) {
  const double d = v.IsNumber() ? v.As<Napi::Number>().DoubleValue() : NAN;
  if (!(d >= min && d <= max) || (whole && std::floor(d) != d)) {
    throw Napi::TypeError::New(env, std::string(name) + " is out of range");
  }
  return d;
}
uint32_t id_arg(const Napi::CallbackInfo& info, size_t i) {
  return uint32_t(number(info.Env(), info[i], "layer id", 0, 4294967295.0, true));
}
std::string string_arg(const Napi::CallbackInfo& info, size_t i, const char* name) {
  if (!info[i].IsString()) throw Napi::TypeError::New(info.Env(), std::string(name) + " must be a string");
  return info[i].As<Napi::String>().Utf8Value();
}

// The validated layer properties lib/document.ts passes; checked again here.
LayerEdit edit_from_js(Napi::Env env, const Napi::Value& v) {
  if (!v.IsObject()) throw Napi::TypeError::New(env, "layer properties must be an object");
  const Napi::Object o = v.As<Napi::Object>();
  LayerEdit e;
  auto text = [&](const char* key, std::optional<std::string>& out) {
    const Napi::Value x = o.Get(key);
    if (x.IsUndefined()) return;
    if (!x.IsString()) throw Napi::TypeError::New(env, std::string(key) + " must be a string");
    out = x.As<Napi::String>().Utf8Value();
  };
  auto flag = [&](const char* key, std::optional<bool>& out) {
    const Napi::Value x = o.Get(key);
    if (x.IsUndefined()) return;
    if (!x.IsBoolean()) throw Napi::TypeError::New(env, std::string(key) + " must be a boolean");
    out = x.As<Napi::Boolean>().Value();
  };
  auto unit = [&](const char* key, std::optional<double>& out) {
    if (const Napi::Value x = o.Get(key); !x.IsUndefined()) out = number(env, x, key, 0, 1, false);
  };
  auto coordinate = [&](const char* key, std::optional<int32_t>& out) {
    if (const Napi::Value x = o.Get(key); !x.IsUndefined()) out = int32_t(number(env, x, key, -300000, 300000, true));
  };
  text("name", e.name);
  text("blendMode", e.blend_mode);
  unit("opacity", e.opacity);
  unit("fill", e.fill);
  flag("visible", e.visible);
  flag("clipped", e.clipped);
  flag("locked", e.locked);
  coordinate("x", e.x);
  coordinate("y", e.y);
  return e;
}

Napi::Array ids_to_js(Napi::Env env, const std::vector<uint32_t>& ids) {
  Napi::Array out = Napi::Array::New(env, ids.size());
  for (uint32_t i = 0; i < ids.size(); ++i) out.Set(i, ids[i]);
  return out;
}

class OpenWorker final : public PromiseWorker {
 public:
  OpenWorker(Napi::Env env, std::string path, const Limits& limits)
      : PromiseWorker(env, "psd_native.open"), path_(std::move(path)), limits_(limits) {}

 private:
  void Run() override { doc_ = open_editable(path_, limits_); }
  Napi::Value Result(Napi::Env env) override { return DocumentObject::Wrap(env, std::move(doc_), limits_); }
  std::string path_;
  Limits limits_;
  RawPsd doc_;
};

class DrawWorker final : public PromiseWorker {
 public:
  DrawWorker(Napi::Env env, RawPsd doc) : PromiseWorker(env, "psd_native.draw"), doc_(std::move(doc)) {}

 private:
  void Run() override { result_ = render_editable(doc_); }
  Napi::Value Result(Napi::Env env) override { return to_js(env, result_); }
  RawPsd doc_;
  RenderResult result_;
};

class SaveWorker final : public PromiseWorker {
 public:
  SaveWorker(Napi::Env env, RawPsd doc, std::string path)
      : PromiseWorker(env, "psd_native.save"), doc_(std::move(doc)), path_(std::move(path)) {}

 private:
  void Run() override { warnings_ = save_editable(doc_, path_); }
  Napi::Value Result(Napi::Env env) override {
    Napi::Object out = Napi::Object::New(env);
    out.Set("warnings", to_js(env, warnings_));
    return out;
  }
  RawPsd doc_;
  std::string path_;
  std::vector<Warning> warnings_;
};

struct ImageSource {
  std::string path;  // or:
  std::vector<uint8_t> rgba;
  uint32_t width = 0, height = 0;
};

class AddImageWorker final : public PromiseWorker {
 public:
  AddImageWorker(Napi::Env env, DocumentObject* target, const Napi::Object& self, ImageSource source, LayerEdit edit,
                 uint32_t parent, uint32_t index, const Limits& limits)
      : PromiseWorker(env, "psd_native.addImage"), target_(target), self_(Napi::Persistent(self)), source_(std::move(source)),
        edit_(std::move(edit)), parent_(parent), index_(index), limits_(limits), depth_(target->doc().depth()),
        version_(target->doc().version()) {}

 private:
  void Run() override {
    pixels_ = source_.path.empty() ? load_rgba(source_.rgba, source_.width, source_.height, depth_, version_)
                                   : load_image(source_.path, depth_, version_, limits_);
  }
  // Back on the main thread, where the document may be changed. self_ keeps it alive.
  Napi::Value Result(Napi::Env env) override {
    return Napi::Number::New(env, target_->doc().add_pixels(std::move(pixels_), edit_, parent_, index_));
  }
  DocumentObject* target_;
  Napi::ObjectReference self_;
  ImageSource source_;
  LayerEdit edit_;
  uint32_t parent_, index_;
  Limits limits_;
  uint16_t depth_, version_;
  RawRecord pixels_;
};

Napi::Value start(PromiseWorker* worker) {
  Napi::Promise promise = worker->Promise();
  worker->Queue();
  return promise;
}

Napi::Value OpenDocument(const Napi::CallbackInfo& info) {
  return start(new OpenWorker(info.Env(), string_arg(info, 0, "path"), limits_from_js(info.Env(), info[1])));
}

// createDocument(width, height, bitDepth, psb, opts)
Napi::Value CreateDocument(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  const Limits limits = limits_from_js(env, info[4]);
  const bool psb = info[3].ToBoolean();
  const double max = psb ? 300000 : 30000;
  const uint32_t w = uint32_t(positive_int(env, info[0], "width", max)), h = uint32_t(positive_int(env, info[1], "height", max));
  const uint64_t depth = positive_int(env, info[2], "bitDepth", 32);
  if (depth != 8 && depth != 16 && depth != 32) throw Napi::TypeError::New(env, "bitDepth must be 8, 16 or 32");
  return DocumentObject::Wrap(env, RawPsd::create(w, h, uint16_t(depth), psb), limits);
}

}  // namespace

void DocumentObject::Register(Napi::Env env, Napi::Object exports) {
  Napi::Function ctor = DefineClass(env, "NativeDocument", {
      InstanceMethod<&DocumentObject::Info>("info"),
      InstanceMethod<&DocumentObject::LayerInfo>("layerInfo"),
      InstanceMethod<&DocumentObject::Find>("find"),
      InstanceMethod<&DocumentObject::Edit>("edit"),
      InstanceMethod<&DocumentObject::Remove>("remove"),
      InstanceMethod<&DocumentObject::Move>("move"),
      InstanceMethod<&DocumentObject::AddGroup>("addGroup"),
      InstanceMethod<&DocumentObject::AddImage>("addImage"),
      InstanceMethod<&DocumentObject::Render>("render"),
      InstanceMethod<&DocumentObject::Save>("save"),
  });
  // One constructor per environment (main thread, worker threads); freed with it.
  env.SetInstanceData(new Napi::FunctionReference(Napi::Persistent(ctor)));
  exports.Set("openDocument", Napi::Function::New(env, OpenDocument, "openDocument"));
  exports.Set("createDocument", Napi::Function::New(env, CreateDocument, "createDocument"));
}

Napi::Object DocumentObject::Wrap(Napi::Env env, RawPsd doc, const Limits& limits) {
  Opened opened{std::move(doc), limits};
  return env.GetInstanceData<Napi::FunctionReference>()->New({Napi::External<Opened>::New(env, &opened)});
}

DocumentObject::DocumentObject(const Napi::CallbackInfo& info) : Napi::ObjectWrap<DocumentObject>(info) {
  // Only Wrap() can construct one: the class isn't exported.
  if (!info[0].IsExternal()) throw Napi::TypeError::New(info.Env(), "use openDocument() or createDocument()");
  Opened* opened = info[0].As<Napi::External<Opened>>().Data();
  doc_ = std::move(opened->doc);
  limits_ = opened->limits;
  external_ = int64_t(doc_.original().size);
  Napi::MemoryManagement::AdjustExternalMemory(info.Env(), external_);
}

void DocumentObject::Finalize(Napi::BasicEnv env) { Napi::MemoryManagement::AdjustExternalMemory(env, -external_); }

Napi::Value DocumentObject::Info(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Napi::Object out = Napi::Object::New(env);
  out.Set("width", doc_.width());
  out.Set("height", doc_.height());
  out.Set("bitDepth", doc_.depth());
  out.Set("format", doc_.version() == 2 ? "psb" : "psd");
  out.Set("layers", ids_to_js(env, doc_.roots()));
  return out;
}

Napi::Value DocumentObject::LayerInfo(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  return guarded(env, [&]() -> Napi::Value {
    const LayerInfoView v = doc_.info(id_arg(info, 0));
    Napi::Object o = Napi::Object::New(env);
    o.Set("id", v.id);
    o.Set("parent", v.parent);
    o.Set("index", v.index);
    o.Set("name", v.name);
    o.Set("type", v.type);
    o.Set("blendMode", v.blend_mode);
    o.Set("x", v.x);
    o.Set("y", v.y);
    o.Set("width", v.width);
    o.Set("height", v.height);
    o.Set("opacity", v.opacity);
    o.Set("fill", v.fill);
    o.Set("visible", v.visible);
    o.Set("clipped", v.clipped);
    o.Set("locked", v.locked);
    o.Set("children", ids_to_js(env, v.children));
    return o;
  });
}

Napi::Value DocumentObject::Find(const Napi::CallbackInfo& info) {
  return Napi::Number::New(info.Env(), doc_.find(string_arg(info, 0, "path")));
}

Napi::Value DocumentObject::Edit(const Napi::CallbackInfo& info) {
  return guarded(info.Env(), [&] {
    doc_.edit(id_arg(info, 0), edit_from_js(info.Env(), info[1]));
    return info.Env().Undefined();
  });
}

Napi::Value DocumentObject::Remove(const Napi::CallbackInfo& info) {
  return guarded(info.Env(), [&] {
    doc_.remove(id_arg(info, 0));
    return info.Env().Undefined();
  });
}

Napi::Value DocumentObject::Move(const Napi::CallbackInfo& info) {
  return guarded(info.Env(), [&] {
    doc_.move(id_arg(info, 0), id_arg(info, 1), id_arg(info, 2));
    return info.Env().Undefined();
  });
}

Napi::Value DocumentObject::AddGroup(const Napi::CallbackInfo& info) {
  return guarded(info.Env(), [&]() -> Napi::Value {
    return Napi::Number::New(info.Env(), doc_.add_group(edit_from_js(info.Env(), info[0]), id_arg(info, 1), id_arg(info, 2)));
  });
}

// addImage(path | { data, width, height }, properties, parent, index): Promise<layer id>
Napi::Value DocumentObject::AddImage(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  ImageSource source;
  if (info[0].IsString()) {
    source.path = string_arg(info, 0, "path");
    if (source.path.empty()) throw Napi::TypeError::New(env, "path must not be empty");
  } else {
    if (!info[0].IsObject()) throw Napi::TypeError::New(env, "the image must be a path or pixels");
    const Napi::Object o = info[0].As<Napi::Object>();
    source.width = uint32_t(positive_int(env, o.Get("width"), "width", 300000));
    source.height = uint32_t(positive_int(env, o.Get("height"), "height", 300000));
    const Napi::Value data = o.Get("data");
    if (!data.IsTypedArray() || data.As<Napi::TypedArray>().ElementSize() != 1) {
      throw Napi::TypeError::New(env, "data must be a Uint8Array");
    }
    const Napi::Uint8Array px = data.As<Napi::Uint8Array>();
    if (px.ByteLength() != size_t(source.width) * source.height * 4) {
      throw Napi::TypeError::New(env, "data must hold width * height * 4 bytes");
    }
    source.rgba.assign(px.Data(), px.Data() + px.ByteLength());  // the caller may reuse its buffer
  }
  LayerEdit edit = edit_from_js(env, info[1]);
  const uint32_t parent = id_arg(info, 2), index = id_arg(info, 3);
  guarded(env, [&] {
    doc_.check_parent(parent);  // before decoding anything
    return env.Undefined();
  });
  return start(new AddImageWorker(env, this, info.This().As<Napi::Object>(), std::move(source), std::move(edit), parent, index, limits_));
}

Napi::Value DocumentObject::Render(const Napi::CallbackInfo& info) { return start(new DrawWorker(info.Env(), doc_)); }

Napi::Value DocumentObject::Save(const Napi::CallbackInfo& info) {
  return start(new SaveWorker(info.Env(), doc_, string_arg(info, 0, "path")));
}

}  // namespace psdnative
