//! Portable indexed triangle lists. Device resources are immutable and
//! retained by recording frames through completion.
use super::*;
use std::num::NonZeroUsize;

/// Maximum number of caller programs in an indexed pipeline.
pub const INDEXED_MAX_FRAGMENTS: usize = sys::OPTICS_GFX_INDEXED_MAX_FRAGMENTS as usize;
/// Maximum edge length of the optional square projection.
pub const INDEXED_MAX_DEPTH_SIZE: u32 = sys::OPTICS_GFX_INDEXED_MAX_DEPTH_SIZE;

/// Local position, opaque linear sRGB, UV with a top-left origin, normal and signed tangent.
pub use sys::optics_gfx_color_vertex as ColorVertex;

fn count(n: usize) -> Result<u32, Error> {
    n.try_into()
        .map_err(|_| Error(sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_RANGE))
}

/// An immutable vertex/index pair. Upload once and share across draws.
pub struct IndexedGeometry(*mut sys::optics_gfx_indexed_geometry);

impl IndexedGeometry {
    /// Indices must address the vertices and form complete triangles.
    /// The portable profile supports up to 2^24 vertices.
    pub fn new(device: &Device, vertices: &[ColorVertex], indices: &[u32]) -> Result<Self, Error> {
        let desc = sys::optics_gfx_indexed_geometry_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_INDEXED_GEOMETRY_DESC,
            vertices: vertices.as_ptr(),
            vertex_count: count(vertices.len())?,
            indices: indices.as_ptr(),
            index_count: count(indices.len())?,
            ..Default::default()
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: C copies both borrowed slices and retains the device on success.
        Error::check(unsafe {
            sys::optics_gfx_indexed_geometry_create(device.raw, &desc, &mut raw)
        })?;
        Ok(Self(raw))
    }
}

impl Drop for IndexedGeometry {
    fn drop(&mut self) {
        // SAFETY: each successful creation yields one owned reference.
        unsafe { sys::optics_gfx_indexed_geometry_release(self.0) };
    }
}

/// Texture magnification and minification filter for [`IndexedTexture`].
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum IndexedFilter {
    #[default]
    Nearest,
    Linear,
}

/// Texture UV wrap mode for [`IndexedTexture`].
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum IndexedAddress {
    #[default]
    Clamp,
    Repeat,
}

/// Immutable straight-alpha sRGB RGBA8. Texels are tightly packed, top to bottom.
/// Opaque draws use alpha < 0.5 cutout in the default shader; blended draws
/// composite continuously using premultiplied or additive blending.
pub struct IndexedTexture(*mut sys::optics_gfx_indexed_texture);

impl IndexedTexture {
    pub fn new(device: &Device, width: u32, height: u32, rgba: &[u8]) -> Result<Self, Error> {
        Self::with_sampler(
            device,
            width,
            height,
            rgba,
            IndexedFilter::Nearest,
            IndexedAddress::Clamp,
        )
    }

    pub fn with_sampler(
        device: &Device,
        width: u32,
        height: u32,
        rgba: &[u8],
        filter: IndexedFilter,
        address: IndexedAddress,
    ) -> Result<Self, Error> {
        let desc = sys::optics_gfx_indexed_texture_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_INDEXED_TEXTURE_DESC,
            width,
            height,
            rgba: rgba.as_ptr(),
            byte_count: rgba.len(),
            filter: match filter {
                IndexedFilter::Nearest => {
                    sys::optics_gfx_indexed_filter::OPTICS_GFX_INDEXED_FILTER_NEAREST
                }
                IndexedFilter::Linear => {
                    sys::optics_gfx_indexed_filter::OPTICS_GFX_INDEXED_FILTER_LINEAR
                }
            },
            address: match address {
                IndexedAddress::Clamp => {
                    sys::optics_gfx_indexed_address::OPTICS_GFX_INDEXED_ADDRESS_CLAMP
                }
                IndexedAddress::Repeat => {
                    sys::optics_gfx_indexed_address::OPTICS_GFX_INDEXED_ADDRESS_REPEAT
                }
            },
            ..Default::default()
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: C checks the byte count before copying the borrowed slice.
        Error::check(unsafe {
            sys::optics_gfx_indexed_texture_create(device.raw, &desc, &mut raw)
        })?;
        Ok(Self(raw))
    }
}

impl Drop for IndexedTexture {
    fn drop(&mut self) {
        // SAFETY: each creation owns one reference.
        unsafe { sys::optics_gfx_indexed_texture_release(self.0) };
    }
}

/// An offline-compiled fragment program for the portable indexed pass.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct IndexedFragment {
    srgb: &'static [u32],
    unorm: &'static [u32],
    wgsl: &'static str,
    reads_depth: bool,
}

impl IndexedFragment {
    /// Construct a program from trusted compiler output.
    ///
    /// # Safety
    /// Both SPIR-V modules must be valid Vulkan fragment shaders and match
    /// the WGSL program and the indexed.h ABI. The entry point is `shade`.
    /// Set 0 has only bindings 0 (sampled float 2D image) and 1 (sampler).
    /// A program with `reads_depth` may also read a depth texture from set
    /// 1 binding 0. No other descriptors or push constants are accessible.
    /// Inputs must conform to indexed.h locations 0..6. Output is opaque vec4 at
    /// location 0, with sRGB transfer only in the UNORM variant.
    pub const unsafe fn from_compiled(
        srgb: &'static [u32],
        unorm: &'static [u32],
        wgsl: &'static str,
        reads_depth: bool,
    ) -> Self {
        Self {
            srgb,
            unorm,
            wgsl,
            reads_depth,
        }
    }

    fn raw(self) -> sys::optics_gfx_indexed_fragment {
        // A release build can eliminate the other backend's program.
        let mut raw = sys::optics_gfx_indexed_fragment::default();
        if cfg!(target_os = "wasi") {
            raw.wgsl = self.wgsl.as_ptr().cast();
            raw.wgsl_bytes = self.wgsl.len();
        } else {
            raw.srgb_spirv = self.srgb.as_ptr();
            raw.srgb_words = self.srgb.len();
            raw.unorm_spirv = self.unorm.as_ptr();
            raw.unorm_words = self.unorm.len();
        }
        raw
    }
}

/// Which views of the same immutable geometry should be drawn.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum IndexedViews {
    #[default]
    Color,
    Both,
    DepthOnly,
}

/// Blending mode for an [`IndexedDraw`]. Blended draws test depth read-only.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum IndexedBlend {
    #[default]
    Opaque,
    Alpha,
    Additive,
}

/// One two-sided triangle list. The column-major transform maps positions to
/// clip space (+Y up, 0 <= Z <= W). Tint multiplies vertex color in linear sRGB.
/// Channels are in `[0, 1]`. Setting `overlay` renders in a second pass that
/// preserves color and clears depth to 1.0 (e.g., first-person viewmodels).
#[derive(Clone, Copy)]
pub struct IndexedDraw<'a> {
    pub geometry: &'a IndexedGeometry,
    /// Opaque white when absent.
    pub texture: Option<&'a IndexedTexture>,
    pub transform: [f32; 16],
    pub tint: [f32; 4],
    /// Normalized UV origin and size. Use `[0., 0., 1., 1.]` for the whole texture.
    pub uv_rect: [f32; 4],
    /// Inverse-transpose linear transform in three padded columns.
    pub normal_transform: [f32; 12],
    /// Two interpolated vec4 parameters for the selected fragment program.
    pub parameters: [f32; 8],
    /// Zero selects built-in texturing. Positive indices are one-based.
    pub fragment_index: u32,
    pub views: IndexedViews,
    pub blend: IndexedBlend,
    pub overlay: bool,
}

/// Depth-tested indexed pipeline for an SDR target of fixed extent and format.
/// Recreate on resize. Creation returns an unsupported error on drivers that
/// lack the indexed pass.
pub struct IndexedPipeline {
    raw: *mut sys::optics_gfx_indexed_pipeline,
    commands: Vec<sys::optics_gfx_indexed_draw>,
}

impl IndexedPipeline {
    pub fn new(device: &Device, target: TargetInfo) -> Result<Self, Error> {
        Self::with_programs(device, target, &[], 0)
    }

    /// Compile a family of fragment programs sharing attachments and vertex layout.
    /// A positive depth size enables a square secondary projection before color.
    pub fn with_programs(
        device: &Device,
        target: TargetInfo,
        fragments: &[IndexedFragment],
        depth_size: u32,
    ) -> Result<Self, Error> {
        if fragments.len() > INDEXED_MAX_FRAGMENTS || depth_size > INDEXED_MAX_DEPTH_SIZE {
            return Err(Error(sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_RANGE));
        }
        if depth_size == 0 && fragments.iter().any(|f| f.reads_depth) {
            return Err(Error(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            ));
        }
        let info = sys::optics_gfx_frame_target_info {
            width: target.width,
            height: target.height,
            format: target.format.raw(),
        };
        let programs: Vec<_> = fragments
            .iter()
            .copied()
            .map(IndexedFragment::raw)
            .collect();
        let desc = sys::optics_gfx_indexed_pipeline_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_INDEXED_PIPELINE_DESC,
            target: info,
            fragments: programs.as_ptr(),
            fragment_count: count(programs.len())?,
            depth_size,
            ..Default::default()
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: descriptors live through creation. The only way to provide
        // custom code is the trusted compiler boundary in IndexedFragment.
        Error::check(unsafe {
            sys::optics_gfx_indexed_pipeline_create(device.raw, &desc, &mut raw)
        })?;
        Ok(Self {
            raw,
            commands: Vec::new(),
        })
    }

    /// Record once, before Canvas, on a full-damage frame. Clear depth to
    /// 1 and color to opaque linear sRGB. Less wins. Follow with a Canvas
    /// session without a clear to overlay 2D commands on the same surface.
    /// `depth_from_clip` maps primary clip to secondary clip in column-major
    /// order. Both views use Y up and zero-to-one depth. Ignored when disabled.
    pub fn draw<'a>(
        &mut self,
        frame: &mut Frame<'_>,
        clear: [f32; 4],
        depth_from_clip: [f32; 16],
        draws: impl IntoIterator<Item = IndexedDraw<'a>>,
    ) -> Result<(), Error> {
        self.commands.clear();
        self.commands
            .extend(draws.into_iter().map(|draw| sys::optics_gfx_indexed_draw {
                geometry: draw.geometry.0,
                texture: draw.texture.map_or(std::ptr::null_mut(), |t| t.0),
                transform: draw.transform,
                tint: draw.tint,
                uv_rect: draw.uv_rect,
                normal_transform: draw.normal_transform,
                parameters: draw.parameters,
                fragment_index: draw.fragment_index,
                flags: {
                    let mut flags = match draw.views {
                        IndexedViews::Color => 0,
                        IndexedViews::Both => {
                            sys::optics_gfx_indexed_flags::OPTICS_GFX_INDEXED_CAST_DEPTH as u32
                        }
                        IndexedViews::DepthOnly => {
                            (sys::optics_gfx_indexed_flags::OPTICS_GFX_INDEXED_CAST_DEPTH as u32)
                                | (sys::optics_gfx_indexed_flags::OPTICS_GFX_INDEXED_DEPTH_ONLY
                                    as u32)
                        }
                    };
                    flags |= match draw.blend {
                        IndexedBlend::Opaque => 0,
                        IndexedBlend::Alpha => {
                            sys::optics_gfx_indexed_flags::OPTICS_GFX_INDEXED_BLEND_ALPHA as u32
                        }
                        IndexedBlend::Additive => {
                            sys::optics_gfx_indexed_flags::OPTICS_GFX_INDEXED_BLEND_ADDITIVE as u32
                        }
                    };
                    if draw.overlay {
                        flags |= sys::optics_gfx_indexed_flags::OPTICS_GFX_INDEXED_OVERLAY as u32;
                    }
                    flags
                },
            }));
        let pass = sys::optics_gfx_indexed_pass {
            pipeline: self.raw,
            draws: self.commands.as_ptr(),
            draw_count: count(self.commands.len())?,
            clear,
            depth_from_clip,
        };
        // SAFETY: the geometries are borrowed for this call. C retains them
        // in the frame before recording and consumes all parameter bytes.
        let result = unsafe { sys::optics_gfx_frame_draw_indexed(frame.raw, &pass) };
        self.commands.clear();
        Error::check(result)
    }
}

impl Drop for IndexedPipeline {
    fn drop(&mut self) {
        // SAFETY: each successful creation yields one owned reference.
        unsafe { sys::optics_gfx_indexed_pipeline_release(self.raw) };
    }
}

struct Variant {
    fragments: Box<[IndexedFragment]>,
    depth_size: u32,
    pipeline: IndexedPipeline,
}

/// Lazily creates indexed pipelines on one retained device for a fixed
/// target extent and format. Create a new cache when the target changes.
///
/// At most `capacity` pipelines remain resident after a selection. A miss
/// creates the replacement before dropping the least recently used entry.
/// Recorded frames independently retain resources until completion.
pub struct IndexedPipelineCache {
    variants: Vec<Variant>,
    capacity: NonZeroUsize,
    device: Device,
    target: TargetInfo,
}

impl IndexedPipelineCache {
    /// Start empty. The first successful [selection](Self::select) sets the
    /// pipeline for subsequent draws.
    pub fn new(device: &Device, target: TargetInfo, capacity: NonZeroUsize) -> Self {
        Self {
            variants: Vec::new(),
            capacity,
            device: device.retain(),
            target,
        }
    }

    /// Select by ordered program contents and projection size. Copies the
    /// fragment descriptors on a miss. Returns `true` for a new pipeline and
    /// `false` for reuse. Failure leaves the selection and eviction order intact.
    pub fn select(
        &mut self,
        fragments: &[IndexedFragment],
        depth_size: u32,
    ) -> Result<bool, Error> {
        if let Some(i) = self.variants.iter().rposition(|variant| {
            variant.depth_size == depth_size && variant.fragments.as_ref() == fragments
        }) {
            // Most recent last. A repeated selection moves no other entries.
            self.variants[i..].rotate_left(1);
            return Ok(false);
        }
        let pipeline =
            IndexedPipeline::with_programs(&self.device, self.target, fragments, depth_size)?;
        if self.variants.len() == self.capacity.get() {
            self.variants.remove(0);
        }
        self.variants.push(Variant {
            fragments: fragments.into(),
            depth_size,
            pipeline,
        });
        Ok(true)
    }

    /// Number of pipelines currently held by this cache.
    pub fn resident_count(&self) -> usize {
        self.variants.len()
    }

    /// Record with the last successfully selected [pipeline](IndexedPipeline::draw).
    /// Returns an invalid state error if no selection has succeeded.
    pub fn draw<'a>(
        &mut self,
        frame: &mut Frame<'_>,
        clear: [f32; 4],
        depth_from_clip: [f32; 16],
        draws: impl IntoIterator<Item = IndexedDraw<'a>>,
    ) -> Result<(), Error> {
        let active = self.variants.last_mut().ok_or(Error(
            sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_STATE,
        ))?;
        active.pipeline.draw(frame, clear, depth_from_clip, draws)
    }
}
