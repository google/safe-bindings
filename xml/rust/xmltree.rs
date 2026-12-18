//! This crate provides C++ bindings for the xmltree crate using an Arena-based document.

use std::sync::atomic::{AtomicU64, Ordering};
use xml::namespace::Namespace;
use xml::writer::{EmitterConfig, XmlEvent};
use crate::xml_util::is_valid_ncname;
use xmltree::{Element, XMLNode};

/// The doc_id value that will be assigned to the next XmlDocument instance.
///
/// This counter is atomic to ensure that each instance of XmlDocument, even if they are created
/// concurrently from different threads, will get a different ID.
static NEXT_DOC_ID: AtomicU64 = AtomicU64::new(1);

/// Lightweight handle representing a node inside an `XmlDocument`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct NodeId {
    /// Index in the document's node storage.
    pub index: u32,
    /// The generation of the slot occupied by this node when it was created. This is used in
    /// subsequent accesses to the node to verify that the slot has not been freed and reused by
    /// another node (-> higher generation counter). Starts at 1; a value of 0 indicates an invalid
    /// handle (e.g. from `Default::default()`).
    pub generation: u32,
    /// A 64-bit id for the document, to catch logic errors when mixing nodes across different
    /// `XmlDocument` instances.
    pub doc_id: u64,
}

/// A struct representing an XML attribute, including its key (local name), optional prefix,
/// namespace URI, and value.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct Attribute {
    pub key: String,
    pub prefix: Option<String>,
    pub namespace_uri: Option<String>,
    pub value: String,
}

/// Types of XML nodes.
///
/// This enum is intended for C++ compatibility (returned by `node_type`).
/// In pure Rust, matching on the variants of `NodeData` is preferred.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum NodeType {
    #[default]
    Element,
    Comment,
    CData,
    Text,
    ProcessingInstruction,
}

/// Default maximum allowed nesting depth of XML elements, matching `libxml`'s default limit.
pub const DEFAULT_MAX_DEPTH: usize = 256;

/// Simplified error struct for XML parsing operations.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ParseError {
    pub message: String,
}

impl std::fmt::Display for ParseError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}", self.message)
    }
}

impl std::error::Error for ParseError {}

/// Error struct for XML DOM tree manipulation operations.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TreeError {
    // The NodeId belongs to a different document.
    DocumentMismatch(NodeId, u64),
    // The given NodeId doesn't exist in the document.
    NodeNotFound(NodeId),
    // The data requested is not present in the node (e.g. calling `node_children` on a `text`
    // node).
    InvalidNodeType,
    // The requested operation would break a tree invariant.
    InvalidOperation(&'static str),
}

impl std::fmt::Display for TreeError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            TreeError::DocumentMismatch(_, _) => {
                write!(f, "Nodes belong to different documents")
            }
            TreeError::NodeNotFound(_) => {
                write!(f, "Node not found in document")
            }
            TreeError::InvalidNodeType => {
                write!(f, "Invalid node type")
            }
            TreeError::InvalidOperation(msg) => {
                write!(f, "{}", msg)
            }
        }
    }
}

impl std::error::Error for TreeError {}

/// Kinds of tree errors.
///
/// This enum is intended for C++ compatibility (returned by the `kind()` method). In pure Rust,
/// matching on the variants of `TreeError` is preferred.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TreeErrorKind {
    DocumentMismatch,
    NodeNotFound,
    InvalidNodeType,
    InvalidOperation,
}

impl TreeError {
    /// Returns the kind of tree error.
    pub fn kind(&self) -> TreeErrorKind {
        match self {
            TreeError::DocumentMismatch(_, _) => TreeErrorKind::DocumentMismatch,
            TreeError::NodeNotFound(_) => TreeErrorKind::NodeNotFound,
            TreeError::InvalidNodeType => TreeErrorKind::InvalidNodeType,
            TreeError::InvalidOperation(_) => TreeErrorKind::InvalidOperation,
        }
    }
}

/// Data specific to each node type.
#[derive(Debug, Clone)]
enum NodeData {
    Element {
        name: String,
        prefix: Option<String>,
        namespace: Option<String>,
        namespaces: Option<Namespace>,
        attributes: Vec<Attribute>,
        children: Vec<NodeId>,
    },
    Comment(String),
    CData(String),
    Text(String),
    ProcessingInstruction {
        name: String,
        data: Option<String>,
    },
}

/// A node in the XML document.
#[derive(Debug, Clone)]
struct Node {
    /// Common for all nodes.
    parent: Option<NodeId>,
    /// Further data depending on the node type.
    data: NodeData,
}

/// A slot that can hold a document Node.
#[derive(Debug, Clone)]
enum Slot<T> {
    /// An Occupied slot holds node data. The generation counter is used to detect NodeIds that
    /// refer to deleted nodes. Starts at 1; a value of 0 indicates an invalid handle (e.g., from
    /// `Default::default()`).
    Occupied { data: T, generation: u32 },
    /// Free slots are organized in a linked list of indices.
    Free { next_free: Option<u32>, generation: u32 },
    /// A slot gets disabled when it reaches the maximum representable generation count. This
    /// prevents old invalid NodeIds from accidentally becoming valid after generation wraparound.
    Disabled,
}

/// Represents an XML document tree. `XmlDocument` owns all the nodes in the tree, and it can also
/// own nodes in a detached state (typically temporarily, during tree edit operations).
///
/// Note that `XmlDocument` assumes the document has a single root node. The underlying `xmltree`
/// has an `Element::parse_all` function that returns any other top-level nodes that might be
/// present in a document (like comments or processing instructions), but it doesn't have a similar
/// `write_all` function so for now we limit ourselves to storing data that we can write back.
///
/// This class is not thread safe. Creating `XmlDocument` objects concurrently from different
/// threads is supported, but a single `XmlDocument` instance can't be used simultaneously from
/// multiple threads.
#[derive(Debug)]
pub struct XmlDocument {
    /// Document id, to check that NodeIds are always used with their document.
    doc_id: u64,
    /// Storage of slots for document nodes.
    slots: Vec<Slot<Node>>,
    /// Head of the free-list for slot reuse.
    free_head: Option<u32>,
    /// Root element of the document. A value of `None` means the root element has been detached
    /// and no other element has been designated as the root yet.
    root: Option<NodeId>,
}

impl Default for XmlDocument {
    fn default() -> Self {
        Self::new()
    }
}

impl XmlDocument {
    /// Creates a new empty `XmlDocument`.
    pub fn new() -> Self {
        Self {
            doc_id: NEXT_DOC_ID.fetch_add(1, Ordering::Relaxed),
            slots: Vec::new(),
            free_head: None,
            root: None,
        }
    }

    /// Returns the root `NodeId` of the document, if present.
    pub fn root(&self) -> Option<NodeId> {
        self.root
    }

    /// Sets the root node. The new root must be a detached `Element`. The old root (if any) will
    /// become detached.
    pub fn set_root(&mut self, new_root_id: NodeId) -> Result<NodeId, TreeError> {
        let new_root = self.find_node(new_root_id)?;
        if !matches!(new_root.data, NodeData::Element { .. }) {
            return Err(TreeError::InvalidNodeType);
        }
        if new_root.parent.is_some() {
            return Err(TreeError::InvalidOperation("set_root argument must be a detached node."));
        }
        self.root = Some(new_root_id);
        Ok(new_root_id)
    }

    /// Finds a node by its NodeId and returns a reference to it. Returns an error if the node
    /// doesn't exist in the document.
    fn find_node(&self, id: NodeId) -> Result<&Node, TreeError> {
        if id.doc_id != self.doc_id {
            log::error!(
                "Mismatched document ID: node ID has doc_id {}, but this document has doc_id {}",
                id.doc_id,
                self.doc_id
            );
            return Err(TreeError::DocumentMismatch(id, self.doc_id));
        }
        match self.slots.get(id.index as usize) {
            Some(Slot::Occupied { data, generation }) if *generation == id.generation => Ok(data),
            _ => Err(TreeError::NodeNotFound(id)),
        }
    }

    /// Finds a node by its NodeId and returns a mutable reference to it. Returns an error if the
    /// node doesn't exist in the document.
    fn find_node_mut(&mut self, id: NodeId) -> Result<&mut Node, TreeError> {
        if id.doc_id != self.doc_id {
            log::error!(
                "Mismatched document ID: node ID has doc_id {}, but this document has doc_id {}",
                id.doc_id,
                self.doc_id
            );
            return Err(TreeError::DocumentMismatch(id, self.doc_id));
        }
        match self.slots.get_mut(id.index as usize) {
            Some(Slot::Occupied { data, generation }) if *generation == id.generation => Ok(data),
            _ => Err(TreeError::NodeNotFound(id)),
        }
    }

    /// Allocates a node and returns its NodeId.
    fn alloc_node(&mut self, node: Node) -> NodeId {
        if let Some(index) = self.free_head {
            let Slot::Free { next_free, generation } = self.slots[index as usize] else {
                unreachable!("Free list pointed to non-free slot");
            };
            self.free_head = next_free;
            self.slots[index as usize] = Slot::Occupied { data: node, generation };
            NodeId { doc_id: self.doc_id, index, generation }
        } else {
            let index = self.slots.len() as u32;
            let generation = 1;
            self.slots.push(Slot::Occupied { data: node, generation });
            NodeId { doc_id: self.doc_id, index, generation }
        }
    }

    /// Returns the `NodeType` of the specified node, or Err if the node doesn't exist in the
    /// document.
    pub fn node_type(&self, id: NodeId) -> Result<NodeType, TreeError> {
        let node = self.find_node(id)?;
        Ok(match &node.data {
            NodeData::Element { .. } => NodeType::Element,
            NodeData::Comment(_) => NodeType::Comment,
            NodeData::CData(_) => NodeType::CData,
            NodeData::Text(_) => NodeType::Text,
            NodeData::ProcessingInstruction { .. } => NodeType::ProcessingInstruction,
        })
    }

    /// Returns the tag name if the node is an Element (or target name for ProcessingInstruction),
    /// or Err if invalid or not an Element/ProcessingInstruction.
    pub fn node_name(&self, id: NodeId) -> Result<&str, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { name, .. } | NodeData::ProcessingInstruction { name, .. } => {
                Ok(name.as_str())
            }
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Returns the namespace prefix if the node exists and is an Element, or Err if invalid.
    pub fn node_prefix(&self, id: NodeId) -> Result<Option<&str>, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { prefix, .. } => Ok(prefix.as_deref()),
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Returns the namespace URI if the node exists and is an Element, or Err if invalid.
    pub fn node_namespace(&self, id: NodeId) -> Result<Option<&str>, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { namespace, .. } => Ok(namespace.as_deref()),
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Returns the attributes of the element if the node exists and is an Element, or Err if
    /// invalid.
    pub fn node_attributes(&self, id: NodeId) -> Result<&[Attribute], TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { attributes, .. } => Ok(attributes.as_slice()),
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Returns the value of the specified attribute matching solely by local name (ignoring
    /// prefix and namespace), or a TreeError if not found. If multiple attributes share the same
    /// local name under different namespaces, returns the first match.
    pub fn get_attribute(&self, id: NodeId, name: &str) -> Result<&str, TreeError> {
        self.find_attribute_by_name(id, name)?
            .ok_or(TreeError::InvalidOperation("Attribute not found"))
    }

    /// Finds the value of the specified attribute matching solely by local name (ignoring prefix
    /// and namespace), returning None if not found. If multiple attributes share the same local
    /// name under different namespaces, returns the first match.
    pub fn find_attribute_by_name(
        &self,
        id: NodeId,
        name: &str,
    ) -> Result<Option<&str>, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { attributes, .. } => {
                Ok(attributes.iter().find(|a| a.key == name).map(|a| a.value.as_str()))
            }
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Finds the value of the specified attribute by name and namespace URI, returning None if not
    /// found. `None` matches attributes with no namespace. Passing an empty string is invalid and
    /// returns an error; use `None` to match attributes with no namespace.
    pub fn find_attribute_by_name_and_namespace(
        &self,
        id: NodeId,
        name: &str,
        namespace_uri: Option<&str>,
    ) -> Result<Option<&str>, TreeError> {
        if namespace_uri == Some("") {
            return Err(TreeError::InvalidOperation("Attribute namespace URI cannot be empty"));
        }
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { attributes, .. } => Ok(attributes
                .iter()
                .find(|a| a.key == name && a.namespace_uri.as_deref() == namespace_uri)
                .map(|a| a.value.as_str())),
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Returns the child `NodeId`s if the node exists and is an Element, or Err otherwise.
    pub fn node_children(&self, id: NodeId) -> Result<&[NodeId], TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { children, .. } => Ok(children.as_slice()),
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Returns the parent `NodeId` of the node (None for root), or Err if invalid.
    pub fn node_parent(&self, id: NodeId) -> Result<Option<NodeId>, TreeError> {
        let node = self.find_node(id)?;
        Ok(node.parent)
    }

    /// Returns the text content of a text/comment/cdata/pi node, or concatenated text of all
    /// descendant text/cdata nodes for Element nodes. For ProcessingInstruction nodes, returns only
    /// the data portion (excluding the target name). Returns `Err` if invalid.
    pub fn node_text(&self, id: NodeId) -> Result<String, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Text(s) | NodeData::Comment(s) | NodeData::CData(s) => Ok(s.clone()),
            NodeData::ProcessingInstruction { data, .. } => Ok(data.clone().unwrap_or_default()),
            NodeData::Element { .. } => {
                let mut text = String::new();
                self.gather_element_text(node, &mut text)?;
                Ok(text)
            }
        }
    }

    fn gather_element_text(&self, node: &Node, out: &mut String) -> Result<(), TreeError> {
        if let NodeData::Element { children, .. } = &node.data {
            for child_id in children {
                let child_node = self.find_node(*child_id)?;
                match &child_node.data {
                    NodeData::Text(s) | NodeData::CData(s) => out.push_str(s),
                    NodeData::Element { .. } => self.gather_element_text(child_node, out)?,
                    _ => {}
                }
            }
        }
        Ok(())
    }

    /// Finds the first child of a node (given by `id`) that has the specified `name`.
    ///
    /// Returns:
    /// - Ok(Some(child_id)) if a child was found
    /// - Ok(None) if the node doesn't have such a child
    /// - Err if the node doesn't exist or is not an element.
    ///
    /// The result node can be an Element or a ProcessingInstruction, that is, nodes with names.
    pub fn find_child_by_name(&self, id: NodeId, name: &str) -> Result<Option<NodeId>, TreeError> {
        let node = self.find_node(id)?;
        let NodeData::Element { children, .. } = &node.data else {
            return Err(TreeError::InvalidNodeType);
        };
        for child_id in children {
            let child_node =
                self.find_node(*child_id).expect("Internal tree corruption: child node not found");
            let child_name = match &child_node.data {
                NodeData::Element { name, .. } | NodeData::ProcessingInstruction { name, .. } => {
                    name
                }
                _ => continue, // skip unnamed nodes
            };
            // NOTE(b/510287837): Add support for prefixes and namespaces.
            if child_name == name {
                return Ok(Some(*child_id));
            }
        }
        Ok(None)
    }

    /// Checks if adding `child_id` as a child of `parent_id` would create a cycle.
    fn check_cycle(&self, parent_id: NodeId, child_id: NodeId) -> Result<(), TreeError> {
        let mut curr = Some(parent_id);
        while let Some(curr_id) = curr {
            if curr_id == child_id {
                return Err(TreeError::InvalidOperation(
                    "Cannot add child: operation would create a cycle",
                ));
            }
            curr = self.find_node(curr_id).ok().and_then(|n| n.parent);
        }
        Ok(())
    }

    /// Adds an existing detached node as a child of `parent_id`.
    ///
    /// The following requirements are enforced:
    /// - The new parent must be an `Element` (it can't be, for example, a comment).
    /// - `child_id` must belong to the same document as `parent_id`.
    /// - `child_id` must be a detached node. That is, `child_id` can't already have a parent, and
    ///   it can't be the document root.
    /// - `child_id` must not be an ancestor of `parent_id` (that is, the insertion must not
    ///   introduce a cycle).
    ///
    /// Returns `Ok(child_id)` on success, or `Err(TreeError)` describing the failure if any
    /// requirement is violated.
    pub fn add_child(&mut self, parent_id: NodeId, child_id: NodeId) -> Result<NodeId, TreeError> {
        // find_node will check that both ids belong to the current document.
        let parent = self.find_node(parent_id)?;
        let child = self.find_node(child_id)?;

        // Child must be detached.
        if child.parent.is_some() {
            return Err(TreeError::InvalidOperation("Child node already has a parent"));
        }

        if Some(child_id) == self.root {
            return Err(TreeError::InvalidOperation("Root node can't be a child"));
        }

        // Parent must be an Element
        if !matches!(parent.data, NodeData::Element { .. }) {
            return Err(TreeError::InvalidNodeType);
        }

        self.check_cycle(parent_id, child_id)?;

        // Apply mutation
        self.find_node_mut(child_id)?.parent = Some(parent_id);
        if let NodeData::Element { children, .. } = &mut self.find_node_mut(parent_id)?.data {
            children.push(child_id);
        }

        Ok(child_id)
    }

    /// Inserts a detached node as a child of `parent_id`, immediately after `ref_child_id`.
    ///
    /// The following requirements are enforced:
    /// - The new parent must be an `Element`.
    /// - `child_id` must belong to the same document as `parent_id`.
    /// - `child_id` must be a detached node. That is, `child_id` can't already have a parent, and
    ///   it can't be the document root.
    /// - `ref_child_id` must be a child of `parent_id`.
    /// - `child_id` must not be an ancestor of `parent_id` (that is, the insertion must not
    ///   introduce a cycle).
    ///
    /// Returns `Ok(child_id)` on success, or `Err(TreeError)` describing the failure if any
    /// requirement is violated.
    pub fn insert_child_after(
        &mut self,
        parent_id: NodeId,
        child_id: NodeId,
        ref_child_id: NodeId,
    ) -> Result<NodeId, TreeError> {
        let parent = self.find_node(parent_id)?;
        let child = self.find_node(child_id)?;
        self.find_node(ref_child_id)?; // Ensure ref_child exists

        if child.parent.is_some() {
            return Err(TreeError::InvalidOperation("Child node already has a parent"));
        }

        if Some(child_id) == self.root {
            return Err(TreeError::InvalidOperation("Root node can't be a child"));
        }

        if !matches!(parent.data, NodeData::Element { .. }) {
            return Err(TreeError::InvalidNodeType);
        }

        let is_ref_child = if let NodeData::Element { children, .. } = &parent.data {
            children.contains(&ref_child_id)
        } else {
            false
        };
        if !is_ref_child {
            return Err(TreeError::InvalidOperation("Reference node is not a child of the parent"));
        }

        self.check_cycle(parent_id, child_id)?;

        // Apply mutation
        self.find_node_mut(child_id)?.parent = Some(parent_id);
        if let NodeData::Element { children, .. } = &mut self.find_node_mut(parent_id)?.data {
            let pos = children.iter().position(|&id| id == ref_child_id).unwrap();
            children.insert(pos + 1, child_id);
        }

        Ok(child_id)
    }

    /// Detaches a node from its parent, converting it into a root of a detached tree.
    ///
    /// If the node has a parent, it is removed from the parent's children list and its parent
    /// pointer is cleared (`None`). If the node is the root of the document, `self.root` is
    /// cleared.
    ///
    /// Returns the id of the detached node.
    pub fn detach_node(&mut self, id: NodeId) -> Result<NodeId, TreeError> {
        let node = self.find_node(id)?;

        // Unlink from parent if present
        if let Some(parent_id) = node.parent {
            let parent_node = self
                .find_node_mut(parent_id)
                .expect("Internal tree corruption: parent node must exist");
            let NodeData::Element { children, .. } = &mut parent_node.data else {
                panic!("Internal tree corruption: parent node must be an element");
            };
            children.retain(|&child| child != id);

            let target_node = self.find_node_mut(id)?;
            target_node.parent = None;
        }

        // Clear root if detaching the root node
        if let Some(root) = self.root
            && root == id
        {
            self.root = None;
        }

        Ok(id)
    }

    /// Deletes a node and all its descendants from the document.
    ///
    /// If the node has a parent, it is removed from the parent's children list.
    /// If the node is the root, the document's root is cleared.
    /// Free slots are placed on the free list for reuse, unless their generation counter
    /// reaches `u32::MAX`, in which case they are permanently disabled.
    ///
    /// Returns the (now invalid) NodeId of the deleted node.
    pub fn delete_node(&mut self, id: NodeId) -> Result<NodeId, TreeError> {
        self.detach_node(id)?;
        self.delete_detached_node(id);
        Ok(id)
    }

    /// Recursively frees a node and all its descendants without updating any parent pointers.
    ///
    /// Useful for internal recursive deletion of subtrees where the parent is already being deleted
    /// (avoiding redundant parent unlinking lookups), or for deleting detached nodes that have no
    /// parent.
    fn delete_detached_node(&mut self, id: NodeId) {
        let node = self.take_slot(id).expect("Internal tree corruption: node to delete must exist");
        let element_children = match node.data {
            NodeData::Element { children, .. } => Some(children),
            _ => None,
        };

        if let Some(children) = element_children {
            for child_id in children {
                self.delete_detached_node(child_id);
            }
        }
    }

    /// Extracts a node from a slot and marks the slot as free (or disabled).
    fn take_slot(&mut self, id: NodeId) -> Result<Node, TreeError> {
        if id.doc_id != self.doc_id {
            return Err(TreeError::DocumentMismatch(id, self.doc_id));
        }
        let index = id.index as usize;
        let current_gen = match self.slots.get(index) {
            Some(Slot::Occupied { generation, .. }) => *generation,
            _ => return Err(TreeError::NodeNotFound(id)),
        };

        if current_gen != id.generation {
            return Err(TreeError::NodeNotFound(id));
        }

        let next_gen = current_gen.saturating_add(1);
        let new_slot = if next_gen == u32::MAX {
            Slot::Disabled
        } else {
            let slot = Slot::Free { next_free: self.free_head, generation: next_gen };
            self.free_head = Some(id.index);
            slot
        };

        let old_slot = std::mem::replace(&mut self.slots[index], new_slot);
        if let Slot::Occupied { data, .. } = old_slot {
            Ok(data)
        } else {
            unreachable!("Verified above that it was Occupied");
        }
    }

    /// Recursively inserts a parsed `xmltree::XMLNode` and its children into the current document.
    fn insert_parsed_node(&mut self, parsed_node: XMLNode, parent_id: Option<NodeId>) -> NodeId {
        // If `parsed_node` is an Element, we'll save its children here until we insert the node
        // and have a parent_id for the children.
        let mut elem_children: Option<Vec<XMLNode>> = None;

        let data = match parsed_node {
            XMLNode::Comment(s) => NodeData::Comment(s),
            XMLNode::CData(s) => NodeData::CData(s),
            XMLNode::Text(s) => NodeData::Text(s),
            XMLNode::ProcessingInstruction(name, pi_data) => {
                NodeData::ProcessingInstruction { name, data: pi_data }
            }
            XMLNode::Element(elem) => {
                elem_children = Some(elem.children);

                let attributes = elem
                    .attributes
                    .into_iter()
                    .map(|(k, v)| Attribute {
                        key: k.local_name,
                        prefix: k.prefix,
                        namespace_uri: k.namespace,
                        value: v,
                    })
                    .collect();
                NodeData::Element {
                    name: elem.name,
                    prefix: elem.prefix,
                    namespace: elem.namespace,
                    namespaces: elem.namespaces.map(|ns| Namespace(ns.0)),
                    attributes,
                    children: Vec::new(),
                }
            }
        };

        let node = Node { parent: parent_id, data };
        let id = self.alloc_node(node);

        // If the parsed node was an element, traverse its children and add them recursively.
        if let Some(parsed_children) = elem_children {
            for child in parsed_children {
                let child_id = self.insert_parsed_node(child, Some(id));
                let NodeData::Element { children, .. } = &mut self
                    .find_node_mut(id)
                    .expect("Node that was just added must exist, tree is corrupted.")
                    .data
                else {
                    unreachable!();
                };
                children.push(child_id);
            }
        }

        id
    }

    /// Creates a new, detached Element node in the document.
    pub fn create_element(&mut self, name: &str) -> NodeId {
        self.alloc_node(Node {
            parent: None,
            data: NodeData::Element {
                name: name.to_string(),
                prefix: None,
                namespace: None,
                namespaces: None,
                attributes: Vec::new(),
                children: Vec::new(),
            },
        })
    }

    /// Creates a new, detached Element node in the document with an optional prefix and namespace
    /// URI.
    ///
    /// Valid combinations of `(prefix, namespace_uri)`:
    /// - `(None, None)`: element with no namespace.
    /// - `(None, Some(uri))`: element in a default (unprefixed) namespace.
    /// - `(Some(p), Some(uri))`: element with a prefixed namespace.
    ///
    /// Passing `Some("")` for either parameter or `Some(_)` for `prefix` with `None` for
    /// `namespace_uri` is invalid and returns an error.
    pub fn create_element_with_ns(
        &mut self,
        name: &str,
        prefix: Option<&str>,
        namespace_uri: Option<&str>,
    ) -> Result<NodeId, TreeError> {
        if prefix.is_some() && namespace_uri.is_none() {
            return Err(TreeError::InvalidOperation(
                "Element prefix cannot be set without namespace URI",
            ));
        }
        if prefix == Some("") {
            return Err(TreeError::InvalidOperation("Element prefix cannot be empty"));
        }
        if namespace_uri == Some("") {
            return Err(TreeError::InvalidOperation("Element namespace URI cannot be empty"));
        }
        Ok(self.alloc_node(Node {
            parent: None,
            data: NodeData::Element {
                name: name.to_string(),
                prefix: prefix.map(|s| s.to_string()),
                namespace: namespace_uri.map(|s| s.to_string()),
                namespaces: None,
                attributes: Vec::new(),
                children: Vec::new(),
            },
        }))
    }

    /// Creates a new, detached Text node in the document.
    pub fn create_text_node(&mut self, content: &str) -> NodeId {
        self.alloc_node(Node { parent: None, data: NodeData::Text(content.to_string()) })
    }

    /// Sets or updates an attribute without prefix/namespace on an Element node.
    pub fn set_attribute(
        &mut self,
        id: NodeId,
        key: &str,
        value: &str,
    ) -> Result<NodeId, TreeError> {
        self.set_attribute_with_ns(id, key, None, None, value)
    }

    /// Sets or updates an attribute with an optional prefix and namespace URI on an Element node.
    /// `prefix` and `namespace_uri` must either both be `Some` (with non-empty strings) or both
    /// be `None`. Passing an empty string for either parameter is invalid and returns an error.
    pub fn set_attribute_with_ns(
        &mut self,
        id: NodeId,
        key: &str,
        prefix: Option<&str>,
        namespace_uri: Option<&str>,
        value: &str,
    ) -> Result<NodeId, TreeError> {
        if prefix.is_some() != namespace_uri.is_some() {
            return Err(TreeError::InvalidOperation(
                "Attribute prefix and namespace_uri must both be set or both be unset",
            ));
        }
        if prefix == Some("") {
            return Err(TreeError::InvalidOperation("Attribute prefix cannot be empty"));
        }
        if namespace_uri == Some("") {
            return Err(TreeError::InvalidOperation("Attribute namespace URI cannot be empty"));
        }
        let node = self.find_node_mut(id)?;
        if let NodeData::Element { attributes, .. } = &mut node.data {
            for attr in attributes.iter_mut() {
                if attr.key == key && attr.namespace_uri.as_deref() == namespace_uri {
                    attr.prefix = prefix.map(|s| s.to_string());
                    attr.value = value.to_string();
                    return Ok(id);
                }
            }
            attributes.push(Attribute {
                key: key.to_string(),
                prefix: prefix.map(|s| s.to_string()),
                namespace_uri: namespace_uri.map(|s| s.to_string()),
                value: value.to_string(),
            });
            Ok(id)
        } else {
            Err(TreeError::InvalidNodeType)
        }
    }

    /// Deletes all attributes matching solely by local name (ignoring prefix and namespace) from
    /// an Element node.
    pub fn delete_attribute(&mut self, id: NodeId, key: &str) -> Result<NodeId, TreeError> {
        let node = self.find_node_mut(id)?;
        if let NodeData::Element { attributes, .. } = &mut node.data {
            attributes.retain(|attr| attr.key != key);
            Ok(id)
        } else {
            Err(TreeError::InvalidNodeType)
        }
    }

    /// Deletes an attribute from an Element node matching the key and optional namespace URI.
    /// `None` matches attributes with no namespace. Passing an empty string is invalid and returns
    /// an error; use `None` to match attributes with no namespace.
    pub fn delete_attribute_by_name_and_namespace(
        &mut self,
        id: NodeId,
        name: &str,
        namespace_uri: Option<&str>,
    ) -> Result<NodeId, TreeError> {
        if namespace_uri == Some("") {
            return Err(TreeError::InvalidOperation("Attribute namespace URI cannot be empty"));
        }
        let node = self.find_node_mut(id)?;
        if let NodeData::Element { attributes, .. } = &mut node.data {
            attributes.retain(|attr| {
                !(attr.key == name && attr.namespace_uri.as_deref() == namespace_uri)
            });
            Ok(id)
        } else {
            Err(TreeError::InvalidNodeType)
        }
    }

    /// Sets the name of an Element node.
    pub fn set_element_name(&mut self, id: NodeId, name: &str) -> Result<NodeId, TreeError> {
        let node = self.find_node_mut(id)?;
        if let NodeData::Element { name: n, .. } = &mut node.data {
            *n = name.to_string();
            Ok(id)
        } else {
            Err(TreeError::InvalidNodeType)
        }
    }

    /// Sets the text content of a Text, Comment, or CData node.
    pub fn set_text(&mut self, id: NodeId, text: &str) -> Result<NodeId, TreeError> {
        let node = self.find_node_mut(id)?;
        match &mut node.data {
            NodeData::Text(s) | NodeData::Comment(s) | NodeData::CData(s) => {
                *s = text.to_string();
                Ok(id)
            }
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    /// Recursively creates a deep copy of a node and all its descendants.
    /// The cloned subtree is detached.
    pub fn clone_node(&mut self, id: NodeId) -> Result<NodeId, TreeError> {
        let node_data = self.find_node(id)?.data.clone();

        let mut cloned_children = Vec::new();
        if let NodeData::Element { ref children, .. } = node_data {
            for child_id in children {
                cloned_children.push(self.clone_node(*child_id)?);
            }
        }

        let new_data = match node_data {
            NodeData::Element { name, prefix, namespace, namespaces, attributes, .. } => {
                NodeData::Element {
                    name,
                    prefix,
                    namespace,
                    namespaces,
                    attributes,
                    children: Vec::new(),
                }
            }
            other => other,
        };

        let new_id = self.alloc_node(Node { parent: None, data: new_data });

        for &child_id in &cloned_children {
            self.find_node_mut(child_id)?.parent = Some(new_id);
        }

        if let NodeData::Element { children, .. } = &mut self.find_node_mut(new_id)?.data {
            *children = cloned_children;
        }

        Ok(new_id)
    }

    fn to_xmltree_element(&self, id: NodeId) -> Result<Element, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { name, prefix, namespace, namespaces, attributes, children } => {
                let mut elem = Element::new(name.as_str());
                elem.prefix = prefix.clone();
                elem.namespace = namespace.clone();
                elem.namespaces = namespaces.clone();
                for attr in attributes {
                    let attr_name = xmltree::AttributeName {
                        local_name: attr.key.clone(),
                        namespace: attr.namespace_uri.clone(),
                        prefix: attr.prefix.clone(),
                    };
                    elem.attributes.insert(attr_name, attr.value.clone());
                }
                for child_id in children {
                    elem.children.push(self.to_xmltree_node(*child_id)?);
                }
                Ok(elem)
            }
            _ => Err(TreeError::InvalidNodeType),
        }
    }

    fn to_xmltree_node(&self, id: NodeId) -> Result<XMLNode, TreeError> {
        let node = self.find_node(id)?;
        match &node.data {
            NodeData::Element { .. } => Ok(XMLNode::Element(self.to_xmltree_element(id)?)),
            NodeData::Comment(s) => Ok(XMLNode::Comment(s.clone())),
            NodeData::CData(s) => Ok(XMLNode::CData(s.clone())),
            NodeData::Text(s) => Ok(XMLNode::Text(s.clone())),
            NodeData::ProcessingInstruction { name, data } => {
                Ok(XMLNode::ProcessingInstruction(name.clone(), data.clone()))
            }
        }
    }

    /// Serializes the entire document to a string.
    pub fn serialize_document(&self) -> Result<String, TreeError> {
        let root_id = self.root.ok_or(TreeError::InvalidOperation("Document has no root"))?;
        let root_elem = self.to_xmltree_element(root_id)?;
        let mut buf = Vec::new();
        root_elem.write(&mut buf).map_err(|_| TreeError::InvalidOperation("Write error"))?;
        String::from_utf8(buf).map_err(|_| TreeError::InvalidOperation("Invalid UTF-8"))
    }

    /// Serializes a specific node and its descendants to a string.
    pub fn serialize_node(&self, id: NodeId) -> Result<String, TreeError> {
        let node = self.find_node(id)?;
        let mut buf = Vec::new();
        let config = EmitterConfig::new().write_document_declaration(false).perform_indent(false);

        match &node.data {
            NodeData::Element { .. } => {
                let elem = self.to_xmltree_element(id)?;
                elem.write_with_config(&mut buf, config)
                    .map_err(|_| TreeError::InvalidOperation("Write error"))?;
            }
            NodeData::Text(s) => {
                config
                    .create_writer(&mut buf)
                    .write(XmlEvent::characters(s.as_str()))
                    .map_err(|_| TreeError::InvalidOperation("Write error"))?;
            }
            NodeData::Comment(s) => {
                config
                    .create_writer(&mut buf)
                    .write(XmlEvent::comment(s.as_str()))
                    .map_err(|_| TreeError::InvalidOperation("Write error"))?;
            }
            NodeData::CData(s) => {
                config
                    .create_writer(&mut buf)
                    .write(XmlEvent::cdata(s.as_str()))
                    .map_err(|_| TreeError::InvalidOperation("Write error"))?;
            }
            NodeData::ProcessingInstruction { name, data } => {
                config
                    .create_writer(&mut buf)
                    .write(XmlEvent::processing_instruction(name.as_str(), data.as_deref()))
                    .map_err(|_| TreeError::InvalidOperation("Write error"))?;
            }
        }
        String::from_utf8(buf).map_err(|_| TreeError::InvalidOperation("Invalid UTF-8"))
    }
}

fn parser_config() -> xmltree::ParserConfig {
    xmltree::ParserConfig::new()
        .ignore_comments(false)
        .whitespace_to_characters(true)
        .allow_multiple_root_elements(false)
        .max_entity_expansion_depth(0)
        .max_entity_expansion_length(0)
}

/// Validates that `local_name` and (if present) `prefix` are valid W3C XML `NCName`s.
///
/// Note: When parsing via `xml-rs`, unprefixed names (`prefix == None`) and element/attribute
/// prefixes before `':'` are already validated by `PullParser::read_qualified_name`. This helper
/// defensively checks both parts so that `validate_qname` upholds the full `QName` contract.
fn validate_qname(prefix: Option<&str>, local_name: &str) -> Result<(), ParseError> {
    if !is_valid_ncname(local_name) || prefix.is_some_and(|p| !is_valid_ncname(p)) {
        let qname = match prefix {
            Some(p) => format!("{p}:{local_name}"),
            None => local_name.to_string(),
        };
        return Err(ParseError { message: format!("Qualified name is invalid: {qname}") });
    }
    Ok(())
}

/// Recursively validates that all element names, attribute names, and declared namespace prefixes
/// in the parsed `Element` tree conform to the W3C XML Namespaces `QName` / `NCName` grammar.
///
/// `xml-rs` (`PullParser::read_qualified_name`) checks `is_name_start_char` only when
/// `qualified_name_buf` is empty, which allows the `LocalPart` after `':'` to start with a
/// non-`NameStartChar` such as a digit, `'-'`, or `'.'` (e.g., `w:8right` or `xml:9ii`).
fn validate_element_qnames(elem: &Element) -> Result<(), ParseError> {
    validate_qname(elem.prefix.as_deref(), &elem.name)?;

    if let Some(ref namespaces) = elem.namespaces {
        for prefix in namespaces.0.keys() {
            if !prefix.is_empty() && !is_valid_ncname(prefix) {
                return Err(ParseError {
                    message: format!("Qualified name is invalid: xmlns:{prefix}"),
                });
            }
        }
    }

    for attr_name in elem.attributes.keys() {
        validate_qname(attr_name.prefix.as_deref(), &attr_name.local_name)?;
    }

    for child in &elem.children {
        if let XMLNode::Element(child_elem) = child {
            validate_element_qnames(child_elem)?;
        }
    }

    Ok(())
}

fn parse_element(
    data: &[u8],
    scanner_max_depth: usize,
    reported_max_depth: usize,
) -> Result<Element, ParseError> {
    crate::entity_declarations::reject_entity_declarations(data)
        .map_err(|e| ParseError { message: e.to_string() })?;

    let config = parser_config();
    let depth_check = crate::nesting_depth::check_nesting_depth(data, scanner_max_depth, config.clone());
    if depth_check == Err(crate::nesting_depth::NestingDepthError::ExceededMaxDepth) {
        return Err(ParseError {
            message: format!("XML exceeded maximum nesting depth of {}", reported_max_depth),
        });
    }

    let parsed_root = Element::parse_with_config(data, config)
        .map_err(|e| ParseError { message: e.to_string() })?;

    if depth_check.is_err() {
        return Err(ParseError { message: "XML failed to parse".to_string() });
    }

    validate_element_qnames(&parsed_root)?;

    Ok(parsed_root)
}

/// Parses the given XML byte slice into an `XmlDocument` arena.
pub fn parse(data: &[u8], max_depth: usize) -> Result<XmlDocument, ParseError> {
    let parsed_root = parse_element(data, max_depth, max_depth)?;

    let mut doc = XmlDocument::new();
    let root_id = doc.insert_parsed_node(XMLNode::Element(parsed_root), None);
    doc.root = Some(root_id);

    Ok(doc)
}

/// Parses an XML fragment and inserts the resulting nodes into the document as children
/// of a new, detached dummy element. Returns the NodeId of the dummy element.
///
/// # Why a Dummy Root?
/// Standard XML parsers strictly enforce the rule that an XML document must have exactly
/// one root element. They will throw a fatal error if given a "fragment" (e.g., multiple
/// sibling elements like `<p>one</p><p>two</p>` without an enclosing parent).
///
/// To bypass this and allow callers to instantiate subtrees directly from strings, this
/// function wraps the fragment in a `<__dummy_root__>` element to satisfy the parser.
/// The caller (e.g., C++ over FFI) receives the `NodeId` of this dummy root, and can then
/// extract its children, transplant them into the actual document, and safely delete the
/// dummy root. Returning a single `NodeId` is also safer and simpler across the FFI
/// boundary than returning a dynamic `Vec<NodeId>`.
pub fn parse_fragment(
    doc: &mut XmlDocument,
    data: &[u8],
    max_depth: usize,
) -> Result<NodeId, ParseError> {
    let mut wrapped = b"<__dummy_root__>".to_vec();
    wrapped.extend_from_slice(data);
    wrapped.extend_from_slice(b"</__dummy_root__>");

    // Account for the synthetic `<__dummy_root__>` wrapper element so `max_depth` applies to the
    // fragment's own element nesting depth.
    let parsed_root = parse_element(wrapped.as_slice(), max_depth.saturating_add(1), max_depth)?;

    Ok(doc.insert_parsed_node(XMLNode::Element(parsed_root), None))
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;

    #[gtest]
    fn test_slot_reuse() -> Result<(), TreeError> {
        let mut doc = XmlDocument::new();

        let id1 = doc.alloc_node(Node { parent: None, data: NodeData::Text("node1".to_string()) });
        let _id2 = doc.alloc_node(Node { parent: None, data: NodeData::Text("node2".to_string()) });

        doc.delete_node(id1)?;

        let id3 = doc.alloc_node(Node { parent: None, data: NodeData::Text("node3".to_string()) });

        expect_eq!(id3.index, id1.index);
        expect_eq!(id3.generation, id1.generation + 1);

        let id4 = doc.alloc_node(Node { parent: None, data: NodeData::Text("node4".to_string()) });

        expect_ne!(id4.index, id1.index);

        Ok(())
    }

    #[gtest]
    fn test_attribute_methods() -> Result<(), TreeError> {
        let mut doc = XmlDocument::new();
        let id = doc.alloc_node(Node {
            parent: None,
            data: NodeData::Element {
                name: "elem".to_string(),
                prefix: None,
                namespace: None,
                namespaces: None,
                attributes: vec![
                    Attribute {
                        key: "foo".to_string(),
                        prefix: None,
                        namespace_uri: None,
                        value: "bar".to_string(),
                    },
                    Attribute {
                        key: "lang".to_string(),
                        prefix: Some("xml".to_string()),
                        namespace_uri: Some("http://www.w3.org/XML/1998/namespace".to_string()),
                        value: "en".to_string(),
                    },
                ],
                children: Vec::new(),
            },
        });

        expect_eq!(doc.get_attribute(id, "foo")?, "bar");
        expect_eq!(
            doc.get_attribute(id, "nonexistent"),
            Err(TreeError::InvalidOperation("Attribute not found"))
        );

        expect_eq!(doc.find_attribute_by_name(id, "foo")?, Some("bar"));
        expect_eq!(doc.find_attribute_by_name(id, "lang")?, Some("en"));
        expect_eq!(doc.find_attribute_by_name(id, "nonexistent")?, None);

        expect_eq!(
            doc.find_attribute_by_name_and_namespace(
                id,
                "lang",
                Some("http://www.w3.org/XML/1998/namespace")
            )?,
            Some("en")
        );
        expect_eq!(
            doc.find_attribute_by_name_and_namespace(id, "lang", Some("http://other.ns"))?,
            None
        );
        expect_eq!(doc.find_attribute_by_name_and_namespace(id, "foo", None)?, Some("bar"));
        expect_eq!(
            doc.find_attribute_by_name_and_namespace(id, "foo", Some("http://other.ns"))?,
            None
        );
        expect_eq!(
            doc.find_attribute_by_name_and_namespace(id, "foo", Some("")),
            Err(TreeError::InvalidOperation("Attribute namespace URI cannot be empty"))
        );

        let text_id =
            doc.alloc_node(Node { parent: None, data: NodeData::Text("text".to_string()) });
        expect_eq!(doc.find_attribute_by_name(text_id, "foo"), Err(TreeError::InvalidNodeType));
        expect_eq!(
            doc.find_attribute_by_name_and_namespace(text_id, "foo", None),
            Err(TreeError::InvalidNodeType)
        );

        Ok(())
    }

    #[gtest]
    fn test_set_attribute_with_ns() -> Result<(), TreeError> {
        let mut doc = XmlDocument::new();
        let id = doc.create_element("elem");

        doc.set_attribute(id, "plain", "val1")?;
        doc.set_attribute_with_ns(id, "attr", Some("p"), Some("http://ns"), "val2")?;

        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 2);
        expect_eq!(attrs[0].key, "plain");
        expect_eq!(attrs[0].prefix, None);
        expect_eq!(attrs[0].namespace_uri, None);
        expect_eq!(attrs[0].value, "val1");

        expect_eq!(attrs[1].key, "attr");
        expect_eq!(attrs[1].prefix, Some("p".to_string()));
        expect_eq!(attrs[1].namespace_uri, Some("http://ns".to_string()));
        expect_eq!(attrs[1].value, "val2");

        // Update existing attribute with ns and a different prefix
        doc.set_attribute_with_ns(id, "attr", Some("new_p"), Some("http://ns"), "updated_val2")?;
        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 2);
        expect_eq!(attrs[1].prefix, Some("new_p".to_string()));
        expect_eq!(attrs[1].value, "updated_val2");

        // Setting only prefix or only namespace_uri should fail
        expect_eq!(
            doc.set_attribute_with_ns(id, "attr2", Some("p"), None, "val"),
            Err(TreeError::InvalidOperation(
                "Attribute prefix and namespace_uri must both be set or both be unset"
            ))
        );
        expect_eq!(
            doc.set_attribute_with_ns(id, "attr2", None, Some("http://ns"), "val"),
            Err(TreeError::InvalidOperation(
                "Attribute prefix and namespace_uri must both be set or both be unset"
            ))
        );
        // Empty prefix or empty namespace_uri should fail
        expect_eq!(
            doc.set_attribute_with_ns(id, "attr3", Some(""), Some("http://ns"), "val"),
            Err(TreeError::InvalidOperation("Attribute prefix cannot be empty"))
        );
        expect_eq!(
            doc.set_attribute_with_ns(id, "attr3", Some("p"), Some(""), "val"),
            Err(TreeError::InvalidOperation("Attribute namespace URI cannot be empty"))
        );

        Ok(())
    }

    #[gtest]
    fn test_delete_attribute() -> Result<(), TreeError> {
        let xml = b"<elem xmlns:p=\"http://ns\" attr=\"plain_val\" p:attr=\"ns_val\" other=\"other_val\"/>";
        let mut doc = parse(xml, DEFAULT_MAX_DEPTH).expect("Failed to parse XML");
        let id = doc.root.expect("Root element should exist");

        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 3);

        // delete_attribute deletes all attributes matching key regardless of namespace
        doc.delete_attribute(id, "attr")?;
        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 1);
        expect_eq!(attrs[0].key, "other");

        // Deleting non-existent attribute succeeds
        doc.delete_attribute(id, "nonexistent")?;

        let text_id =
            doc.alloc_node(Node { parent: None, data: NodeData::Text("text".to_string()) });
        expect_eq!(doc.delete_attribute(text_id, "attr"), Err(TreeError::InvalidNodeType));

        Ok(())
    }

    #[gtest]
    fn test_delete_attribute_by_name_and_namespace() -> Result<(), TreeError> {
        let xml = b"<elem xmlns:p=\"http://ns\" attr=\"plain_val\" p:attr=\"ns_val\"/>";
        let mut doc = parse(xml, DEFAULT_MAX_DEPTH).expect("Failed to parse XML");
        let id = doc.root.expect("Root element should exist");

        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 2);

        // Deleting with namespace only deletes the namespaced attribute
        doc.delete_attribute_by_name_and_namespace(id, "attr", Some("http://ns"))?;
        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 1);
        expect_eq!(attrs[0].key, "attr");
        expect_eq!(attrs[0].namespace_uri, None);

        // Deleting with None deletes the unprefixed attribute
        doc.delete_attribute_by_name_and_namespace(id, "attr", None)?;
        let attrs = doc.node_attributes(id)?;
        expect_eq!(attrs.len(), 0);

        // Empty namespace URI should fail
        expect_eq!(
            doc.delete_attribute_by_name_and_namespace(id, "attr", Some("")),
            Err(TreeError::InvalidOperation("Attribute namespace URI cannot be empty"))
        );

        let text_id =
            doc.alloc_node(Node { parent: None, data: NodeData::Text("text".to_string()) });
        expect_eq!(
            doc.delete_attribute_by_name_and_namespace(text_id, "attr", None),
            Err(TreeError::InvalidNodeType)
        );

        Ok(())
    }

    fn make_nested_xml(depth: usize) -> Vec<u8> {
        let mut xml = Vec::with_capacity(depth * 7);
        for _ in 0..depth {
            xml.extend_from_slice(b"<a>");
        }
        for _ in 0..depth {
            xml.extend_from_slice(b"</a>");
        }
        xml
    }

    macro_rules! parameterized_parse_depth_tests {
        ($($name:ident: ($xml:expr, $max_depth:expr, $expect_ok:expr),)*) => {
            $(
                #[gtest]
                fn $name() {
                    let xml = $xml;
                    expect_eq!(parse(xml.as_ref(), $max_depth).is_ok(), $expect_ok);
                }
            )*
        };
    }

    parameterized_parse_depth_tests! {
        test_parse_custom_nesting_depth_below_limit:
            (b"<a><b><c/></b></a>", 4, true),
        test_parse_custom_nesting_depth_at_limit:
            (b"<a><b><c/></b></a>", 3, true),
        test_parse_custom_nesting_depth_above_limit:
            (b"<a><b><c/></b></a>", 2, false),
        test_parse_custom_nesting_depth_zero_limit:
            (b"<a><b><c/></b></a>", 0, false),
        test_parse_custom_nesting_depth_above_default_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH + 1),
            DEFAULT_MAX_DEPTH + 1,
            true
        ),
        test_parse_default_nesting_depth_below_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH - 1),
            DEFAULT_MAX_DEPTH,
            true
        ),
        test_parse_default_nesting_depth_at_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH),
            DEFAULT_MAX_DEPTH,
            true
        ),
        test_parse_default_nesting_depth_above_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH + 1),
            DEFAULT_MAX_DEPTH,
            false
        ),
    }

    macro_rules! parameterized_parse_fragment_depth_tests {
        ($($name:ident: ($xml:expr, $max_depth:expr, $expect_ok:expr),)*) => {
            $(
                #[gtest]
                fn $name() {
                    let mut doc = XmlDocument::new();
                    let xml = $xml;
                    expect_eq!(parse_fragment(&mut doc, xml.as_ref(), $max_depth).is_ok(), $expect_ok);
                }
            )*
        };
    }

    parameterized_parse_fragment_depth_tests! {
        test_parse_fragment_custom_nesting_depth_below_limit:
            (b"<a><b><c/></b></a>", 4, true),
        test_parse_fragment_custom_nesting_depth_at_limit:
            (b"<a><b><c/></b></a>", 3, true),
        test_parse_fragment_custom_nesting_depth_above_limit:
            (b"<a><b><c/></b></a>", 2, false),
        test_parse_fragment_custom_nesting_depth_zero_limit_element:
            (b"<a/>", 0, false),
        test_parse_fragment_custom_nesting_depth_zero_limit_text_only:
            (b"text only", 0, true),
        test_parse_fragment_custom_nesting_depth_siblings_at_limit:
            (b"<a/><b><c/></b>", 2, true),
        test_parse_fragment_custom_nesting_depth_siblings_above_limit:
            (b"<a/><b><c/></b>", 1, false),
        test_parse_fragment_custom_nesting_depth_above_default_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH + 1),
            DEFAULT_MAX_DEPTH + 1,
            true
        ),
        test_parse_fragment_default_nesting_depth_below_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH - 1),
            DEFAULT_MAX_DEPTH,
            true
        ),
        test_parse_fragment_default_nesting_depth_at_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH),
            DEFAULT_MAX_DEPTH,
            true
        ),
        test_parse_fragment_default_nesting_depth_above_limit: (
            make_nested_xml(DEFAULT_MAX_DEPTH + 1),
            DEFAULT_MAX_DEPTH,
            false
        ),
    }

    #[gtest]
    fn test_parse_malformed_xml_within_depth_preserves_syntax_error() {
        let err = parse(b"<root><unclosed></root>", DEFAULT_MAX_DEPTH)
            .expect_err("Expected malformed XML to fail parsing");
        expect_that!(err.message, contains_substring("Unexpected closing tag"));
    }

    #[gtest]
    fn test_parse_exceeding_nesting_depth_returns_depth_error() {
        let err = parse(b"<a><b><c/></b></a>", 2)
            .expect_err("Expected XML exceeding max_depth to fail parsing");
        expect_that!(err.message, contains_substring("XML exceeded maximum nesting depth of 2"));
    }

    #[gtest]
    fn test_parse_fragment_malformed_xml_within_depth_preserves_syntax_error() {
        let mut doc = XmlDocument::new();
        let err = parse_fragment(&mut doc, b"<child><unclosed>", DEFAULT_MAX_DEPTH)
            .expect_err("Expected malformed XML fragment to fail parsing");
        expect_that!(err.message, contains_substring("Unexpected closing tag"));
    }

    #[gtest]
    fn test_parse_fragment_exceeding_nesting_depth_returns_depth_error() {
        let mut doc = XmlDocument::new();
        let err = parse_fragment(&mut doc, b"<a><b><c/></b></a>", 2)
            .expect_err("Expected XML fragment exceeding max_depth to fail parsing");
        expect_that!(err.message, contains_substring("XML exceeded maximum nesting depth of 2"));
    }

    #[gtest]
    fn test_parse_deep_prefix_followed_by_syntax_error_returns_depth_error() {
        let mut xml = b"<a>".repeat(DEFAULT_MAX_DEPTH + 1);
        xml.extend_from_slice(b"<<<garbage");
        let err = parse(&xml, DEFAULT_MAX_DEPTH)
            .expect_err("Expected deep malformed XML to fail nesting depth check");
        expect_that!(err.message, contains_substring("XML exceeded maximum nesting depth of 256"));
    }

    #[gtest]
    fn test_parse_fragment_wrapper_breakout_exceeding_depth_returns_syntax_error() {
        let mut doc = XmlDocument::new();
        let mut frag = b"</__dummy_root__><x>".to_vec();
        frag.extend_from_slice(&make_nested_xml(DEFAULT_MAX_DEPTH + 1));
        frag.extend_from_slice(b"</x><__dummy_root__>");
        let err = parse_fragment(&mut doc, &frag, DEFAULT_MAX_DEPTH)
            .expect_err("Expected fragment wrapper breakout exceeding max_depth to fail");
        expect_that!(err.message, contains_substring("Unexpected token: <"));
        expect_that!(err.message, not(contains_substring("exceeded maximum nesting depth")));
    }

    macro_rules! parameterized_multiple_roots_tests {
        ($($name:ident: $xml:expr,)*) => {
            $(
                #[gtest]
                fn $name() {
                    let err = parse($xml, DEFAULT_MAX_DEPTH)
                        .expect_err("Expected multi-root XML to fail parsing");
                    expect_that!(err.message, contains_substring("Unexpected token: <"));
                }
            )*
        };
    }

    parameterized_multiple_roots_tests! {
        test_parse_rejects_multiple_roots_elements: b"<a>1</a><b>2</b>",
        test_parse_rejects_multiple_roots_self_closing: b"<a/><b/>",
        test_parse_rejects_multiple_roots_with_comment: b"<a>1</a><!-- c --><b>2</b>",
    }

    #[gtest]
    fn test_parse_accepts_single_root_with_prolog_and_epilog_misc() -> Result<(), TreeError> {
        let doc = parse(b"<!-- pre --><a>1</a><!-- post --><?pi d?>  ", DEFAULT_MAX_DEPTH)
            .expect("Expected valid single-root XML with prolog and epilog to parse");
        let root_id = doc.root.expect("Root element should exist");
        expect_eq!(doc.node_name(root_id)?, "a");
        expect_eq!(doc.node_text(root_id)?, "1");
        Ok(())
    }

    macro_rules! parameterized_fragment_breakout_tests {
        ($($name:ident: ($frag:expr, $expected_substr:expr),)*) => {
            $(
                #[gtest]
                fn $name() {
                    let mut doc = XmlDocument::new();
                    let err = parse_fragment(&mut doc, $frag, DEFAULT_MAX_DEPTH)
                        .expect_err("Expected fragment wrapper breakout to fail parsing");
                    expect_that!(err.message, contains_substring($expected_substr));
                }
            )*
        };
    }

    parameterized_fragment_breakout_tests! {
        test_parse_fragment_rejects_breakout_trailing_element: (
            b"<p>ok</p></__dummy_root__><evil/><__dummy_root__>",
            "Unexpected token: <"
        ),
        test_parse_fragment_rejects_breakout_reopen_wrapper: (
            b"</__dummy_root__><__dummy_root__>",
            "Unexpected token: <"
        ),
        test_parse_fragment_rejects_breakout_comment_then_reopen: (
            b"<p>ok</p></__dummy_root__><!-- evil --><__dummy_root__>",
            "Unexpected token: <"
        ),
        test_parse_fragment_rejects_breakout_early_close_only: (
            b"<p>ok</p></__dummy_root__>",
            "Unexpected token: </"
        ),
        test_parse_fragment_rejects_breakout_unclosed_comment: (
            b"<p>ok</p></__dummy_root__><!--",
            "Unexpected end of stream"
        ),
    }

    #[gtest]
    fn test_parse_fragment_accepts_valid_siblings_misc_and_nested_dummy_root(
    ) -> Result<(), TreeError> {
        let mut doc = XmlDocument::new();

        let siblings_root = parse_fragment(&mut doc, b"<p>one</p><p>two</p>", DEFAULT_MAX_DEPTH)
            .expect("Expected multi-sibling fragment to parse");
        let sibling_children = doc.node_children(siblings_root)?;
        expect_eq!(sibling_children.len(), 2);
        expect_eq!(doc.node_name(sibling_children[0])?, "p");
        expect_eq!(doc.node_text(sibling_children[0])?, "one");
        expect_eq!(doc.node_name(sibling_children[1])?, "p");
        expect_eq!(doc.node_text(sibling_children[1])?, "two");

        let empty_root = parse_fragment(&mut doc, b"", DEFAULT_MAX_DEPTH)
            .expect("Expected empty fragment to parse");
        expect_eq!(doc.node_children(empty_root)?.len(), 0);

        let text_root = parse_fragment(&mut doc, b"plain text", DEFAULT_MAX_DEPTH)
            .expect("Expected text-only fragment to parse");
        expect_eq!(doc.node_text(text_root)?, "plain text");

        let comment_root = parse_fragment(&mut doc, b"<!-- comment -->", DEFAULT_MAX_DEPTH)
            .expect("Expected comment-only fragment to parse");
        let comment_children = doc.node_children(comment_root)?;
        expect_eq!(comment_children.len(), 1);
        expect_eq!(doc.node_type(comment_children[0])?, NodeType::Comment);

        let nested_dummy_root =
            parse_fragment(&mut doc, b"<__dummy_root__>nested</__dummy_root__>", DEFAULT_MAX_DEPTH)
                .expect("Expected legitimately nested <__dummy_root__> fragment to parse");
        let nested_children = doc.node_children(nested_dummy_root)?;
        expect_eq!(nested_children.len(), 1);
        expect_eq!(doc.node_name(nested_children[0])?, "__dummy_root__");
        expect_eq!(doc.node_text(nested_children[0])?, "nested");

        Ok(())
    }

    macro_rules! parameterized_invalid_qname_tests {
        ($($name:ident: ($xml:expr, $expected_qname:expr),)*) => {
            $(
                #[gtest]
                fn $name() {
                    let expected_msg = format!("Qualified name is invalid: {}", $expected_qname);
                    let err = parse($xml, DEFAULT_MAX_DEPTH)
                        .expect_err("Expected invalid QName to fail parse");
                    expect_that!(err.message, contains_substring(expected_msg.as_str()));

                    let mut doc = XmlDocument::new();
                    let frag_err = parse_fragment(&mut doc, $xml, DEFAULT_MAX_DEPTH)
                        .expect_err("Expected invalid QName to fail parse_fragment");
                    expect_that!(frag_err.message, contains_substring(expected_msg.as_str()));
                }
            )*
        };
    }

    parameterized_invalid_qname_tests! {
        test_invalid_qname_element_local_starts_with_digit: (
            b"<w:root xmlns:w=\"http://ns\"><w:8right w:w=\"45\"/></w:root>",
            "w:8right"
        ),
        test_invalid_qname_element_local_starts_with_hyphen: (
            b"<w:root xmlns:w=\"http://ns\"><w:-elem/></w:root>",
            "w:-elem"
        ),
        test_invalid_qname_element_local_starts_with_dot: (
            b"<w:root xmlns:w=\"http://ns\"><w:.elem/></w:root>",
            "w:.elem"
        ),
        test_invalid_qname_attribute_local_starts_with_digit: (
            b"<!--J--><a i=\"\" xml:9ii=\"\"/>",
            "xml:9ii"
        ),
        test_invalid_qname_attribute_local_starts_with_hyphen: (
            b"<a xmlns:w=\"http://ns\" w:-attr=\"val\"/>",
            "w:-attr"
        ),
        test_invalid_qname_xmlns_prefix_starts_with_digit: (
            b"<a xmlns:1=\"http://ns\"/>",
            "xmlns:1"
        ),
    }

    #[gtest]
    fn test_validate_qname_valid() {
        expect_eq!(validate_qname(None, "elem"), Ok(()));
        expect_eq!(validate_qname(None, "_elem-1.0"), Ok(()));
        expect_eq!(validate_qname(Some("ns"), "elem"), Ok(()));
        expect_eq!(validate_qname(Some("_ns-1.0"), "attr_2"), Ok(()));
    }

    macro_rules! parameterized_validate_qname_invalid_tests {
        ($($name:ident: ($prefix:expr, $local_name:expr, $expected_qname:expr),)*) => {
            $(
                #[gtest]
                fn $name() {
                    expect_eq!(
                        validate_qname($prefix, $local_name),
                        Err(ParseError {
                            message: format!("Qualified name is invalid: {}", $expected_qname),
                        })
                    );
                }
            )*
        };
    }

    parameterized_validate_qname_invalid_tests! {
        test_validate_qname_unprefixed_empty: (None, "", ""),
        test_validate_qname_unprefixed_embedded_colon: (None, "a:b", "a:b"),
        test_validate_qname_unprefixed_starts_with_digit: (None, "1elem", "1elem"),
        test_validate_qname_unprefixed_starts_with_hyphen: (None, "-elem", "-elem"),
        test_validate_qname_prefix_empty: (Some(""), "elem", ":elem"),
        test_validate_qname_prefix_starts_with_digit: (Some("1ns"), "elem", "1ns:elem"),
        test_validate_qname_prefix_starts_with_hyphen: (Some("-ns"), "elem", "-ns:elem"),
        test_validate_qname_prefix_embedded_colon: (Some("ns1:ns2"), "elem", "ns1:ns2:elem"),
        test_validate_qname_prefixed_local_empty: (Some("ns"), "", "ns:"),
        test_validate_qname_prefixed_local_embedded_colon: (Some("ns"), "a:b", "ns:a:b"),
        test_validate_qname_prefixed_local_starts_with_digit: (Some("ns"), "8right", "ns:8right"),
    }

    fn encode_utf16le_with_bom(xml: &str) -> Vec<u8> {
        let mut bytes = vec![0xFF, 0xFE];
        for unit in xml.encode_utf16() {
            bytes.extend_from_slice(&unit.to_le_bytes());
        }
        bytes
    }

    fn encode_utf16be_with_bom(xml: &str) -> Vec<u8> {
        let mut bytes = vec![0xFE, 0xFF];
        for unit in xml.encode_utf16() {
            bytes.extend_from_slice(&unit.to_be_bytes());
        }
        bytes
    }

    fn make_sequential_text_blowup_xml() -> Vec<u8> {
        let payload = "A".repeat(10_000);
        let refs = "&a;".repeat(20_000);
        format!("<!DOCTYPE r [<!ENTITY a \"{payload}\">]><r>{refs}</r>").into_bytes()
    }

    fn make_sequential_attribute_blowup_xml() -> Vec<u8> {
        let payload = "A".repeat(10_000);
        let refs = "&a;".repeat(10_000);
        format!("<!DOCTYPE r [<!ENTITY a \"{payload}\">]><r attr=\"{refs}\"/>").into_bytes()
    }

    fn make_parameter_entity_exponential_xml() -> Vec<u8> {
        let mut dtd = String::from("<!DOCTYPE r [<!ENTITY % p0 \"AAAAAAAAAA\">");
        for i in 1..=25 {
            let prev = i - 1;
            dtd.push_str(&format!("<!ENTITY % p{i} \"%p{prev};%p{prev};\">"));
        }
        dtd.push_str("]><r/>");
        dtd.into_bytes()
    }

    fn make_parameter_entity_sequential_dtd_xml() -> Vec<u8> {
        let payload = " ".repeat(10_000);
        let refs = "%p;".repeat(10_000);
        format!("<!DOCTYPE r [<!ENTITY % p \"{payload}\">{refs}]><r/>").into_bytes()
    }

    macro_rules! parameterized_rejected_entity_declaration_tests {
        ($($name:ident: $xml:expr,)*) => {
            $(
                #[gtest]
                fn $name() {
                    let xml = $xml;
                    let err = parse(xml.as_ref(), DEFAULT_MAX_DEPTH)
                        .expect_err("Expected XML with <!ENTITY> declaration to be rejected");
                    expect_eq!(err.message, "XML entity declarations are not allowed");
                }
            )*
        };
    }

    parameterized_rejected_entity_declaration_tests! {
        test_rejects_simple_internal_entity_referenced:
            b"<!DOCTYPE r [<!ENTITY e \"hello\">]><r>&e;</r>",
        test_rejects_simple_internal_entity_unreferenced:
            b"<!DOCTYPE r [<!ENTITY e \"hello\">]><r>ok</r>",
        test_rejects_external_system_entity:
            b"<!DOCTYPE r [<!ENTITY e SYSTEM \"file:///etc/passwd\">]><r>&e;</r>",
        test_rejects_external_public_entity:
            b"<!DOCTYPE r [<!ENTITY e PUBLIC \"-//id//\" \"http://example.com\">]><r/>",
        test_rejects_parameter_entity_definition:
            b"<!DOCTYPE r [<!ENTITY % pe \"x\">]><r/>",
        test_rejects_sequential_text_blowup: make_sequential_text_blowup_xml(),
        test_rejects_sequential_attribute_blowup: make_sequential_attribute_blowup_xml(),
        test_rejects_parameter_entity_exponential_expansion:
            make_parameter_entity_exponential_xml(),
        test_rejects_parameter_entity_sequential_dtd_expansion:
            make_parameter_entity_sequential_dtd_xml(),
        test_rejects_utf8_bom_entity:
            b"\xEF\xBB\xBF<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_utf16le_bom_entity:
            encode_utf16le_with_bom("<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"),
        test_rejects_utf16be_bom_entity:
            encode_utf16be_with_bom("<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"),
        test_rejects_utf16le_bom_with_surrogate_comment_before_entity:
            encode_utf16le_with_bom("<!-- \u{1F600} --><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>"),
        test_rejects_latin1_with_non_utf8_prolog_comment_entity:
            b"<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><!-- caf\xE9 --><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_doctype_without_space_after_keyword:
            b"<!DOCTYPEroot [<!ENTITY e \"x\">]><root>&e;</root>",
        test_rejects_doctype_repeated_internal_subsets:
            b"<!DOCTYPE r [][<!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_doctype_system_literal_containing_bracket_before_subset:
            b"<!DOCTYPE r SYSTEM \"a[b\" [<!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_doctype_public_and_system_literals_before_subset:
            b"<!DOCTYPE r PUBLIC \"a[b\" 'c[d' [<!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_doctype_attlist_quoted_gt_before_entity:
            b"<!DOCTYPE r [<!ATTLIST r a CDATA \">\"> <!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_doctype_tab_after_entity_keyword:
            b"<!DOCTYPE r [<!ENTITY\te \"x\">]><r>&e;</r>",
        test_rejects_doctype_pi_containing_gt_before_entity:
            b"<!DOCTYPE r [ <?pi > ??> <!ENTITY e \"x\"> ]><r>&e;</r>",
        test_rejects_prolog_pi_with_double_question_before_doctype:
            b"<?pi ??><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
    }

    macro_rules! parameterized_rejected_bare_quote_in_doctype_tests {
        ($($name:ident: $xml:expr,)*) => {
            $(
                #[gtest]
                fn $name() {
                    let err = parse($xml, DEFAULT_MAX_DEPTH)
                        .expect_err("Expected bare quote in DOCTYPE internal subset to be rejected");
                    expect_eq!(err.message, "Unexpected quote in DOCTYPE internal subset");
                }
            )*
        };
    }

    parameterized_rejected_bare_quote_in_doctype_tests! {
        test_rejects_doctype_string_containing_bracket_before_entity:
            b"<!DOCTYPE r [\"a]b\" <!ENTITY e \"x\">]><r>&e;</r>",
        test_rejects_doctype_string_with_comment_masking_quote_before_entity:
            b"<!DOCTYPE r [ \"<!-- \" -->\" <!ENTITY e \"x\"> ]><r>&e;</r>",
        test_rejects_doctype_string_with_cdata_masking_quote_before_entity:
            b"<!DOCTYPE r [ \"<![CDATA[\" \"]]>\" <!ENTITY e \"x\"> ]><r>&e;</r>",
        test_rejects_doctype_string_with_markup_decl_quote_before_entity:
            b"<!DOCTYPE r [ \"<!A '\"' >\" <!ENTITY e \"x\"> ]><r>&e;</r>",
        test_rejects_doctype_string_with_gt_then_doctype_restore_before_entity:
            b"<!DOCTYPE r [ \">\" \"<!DOCTYPE\" <!ENTITY e \"x\"> ]><r>&e;</r>",
    }

    #[gtest]
    fn test_parse_fragment_rejects_custom_entities_and_doctype_breakout() {
        let mut doc = XmlDocument::new();
        expect_true!(parse_fragment(&mut doc, b"<x>&custom;</x>", DEFAULT_MAX_DEPTH).is_err());
        expect_true!(parse_fragment(
            &mut doc,
            b"<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>",
            DEFAULT_MAX_DEPTH,
        )
        .is_err());
        expect_true!(parse_fragment(
            &mut doc,
            b"</__dummy_root__><!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r><__dummy_root__>",
            DEFAULT_MAX_DEPTH,
        )
        .is_err());
    }

    #[gtest]
    fn test_accepts_predefined_entities_char_refs_and_entity_free_doctypes() -> Result<(), TreeError>
    {
        let xml = b"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\
            <!-- <!ENTITY fake \"x\"> -->\
            <?pi <!ENTITY fake \"x\"> ?>\
            <!DOCTYPE root SYSTEM \"http://example.com/a[ENTITY]\" [\
                <!-- <!ENTITY commented \"x\"> -->\
                <?pi <!ENTITY pi_entity \"x\"> ?>\
                <!ELEMENT root (#PCDATA)>\
                <!ATTLIST root a CDATA \"<!ENTITY fake 'x'>]\">\
                <!NOTATION n SYSTEM \"http://example.com/n\">\
            ]>\
            <root a=\"&lt;&gt;&amp;&apos;&quot;&#65;&#x42;\">&lt;&gt;&amp;&apos;&quot;&#65;&#x42;<![CDATA[<!ENTITY cdata \"x\">]]></root>";
        let doc = parse(xml, DEFAULT_MAX_DEPTH)
            .expect("Expected entity-free DOCTYPE and predefined entities to parse");
        let root_id = doc.root.expect("Root element should exist");
        expect_eq!(doc.get_attribute(root_id, "a")?, "<>&'\"AB");
        expect_eq!(doc.node_text(root_id)?, "<>&'\"AB<!ENTITY cdata \"x\">");

        let mut frag_doc = XmlDocument::new();
        let frag_root = parse_fragment(
            &mut frag_doc,
            b"<x>&lt;&gt;&amp;&apos;&quot;&#65;&#x42;</x>",
            DEFAULT_MAX_DEPTH,
        )
        .expect("Expected predefined entities in fragment to parse");
        expect_eq!(frag_doc.node_text(frag_root)?, "<>&'\"AB");

        Ok(())
    }

    #[gtest]
    fn test_accepts_simple_entity_free_doctype() -> Result<(), TreeError> {
        let doc = parse(b"<!DOCTYPE html><html/>", DEFAULT_MAX_DEPTH)
            .expect("Expected simple entity-free DOCTYPE to parse");
        let root_id = doc.root.expect("Root element should exist");
        expect_eq!(doc.node_name(root_id)?, "html");
        Ok(())
    }

    #[gtest]
    fn test_create_element_with_ns() -> Result<(), TreeError> {
        let mut doc = parse(
            b"<w:doc xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"/>",
            DEFAULT_MAX_DEPTH,
        )
        .expect("Failed to parse document");
        let root_id = doc.root.expect("Root element should exist");

        // Prefixed namespaced element inherits ancestor xmlns:w cleanly on serialization.
        let run_id = doc.create_element_with_ns(
            "t",
            Some("w"),
            Some("http://schemas.openxmlformats.org/wordprocessingml/2006/main"),
        )?;
        expect_eq!(doc.node_name(run_id)?, "t");
        expect_eq!(doc.node_prefix(run_id)?, Some("w"));
        expect_eq!(
            doc.node_namespace(run_id)?,
            Some("http://schemas.openxmlformats.org/wordprocessingml/2006/main")
        );
        let text_id = doc.create_text_node("hello");
        doc.add_child(run_id, text_id)?;
        doc.add_child(root_id, run_id)?;

        let serialized = doc.serialize_document()?;
        expect_eq!(
            serialized,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\
            <w:doc xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">\
            <w:t>hello</w:t></w:doc>"
        );

        // Default-namespace element (prefix = None, namespace_uri = Some(...)).
        let default_ns_elem =
            doc.create_element_with_ns("item", None, Some("http://example.com/default"))?;
        expect_eq!(doc.node_name(default_ns_elem)?, "item");
        expect_eq!(doc.node_prefix(default_ns_elem)?, None);
        expect_eq!(doc.node_namespace(default_ns_elem)?, Some("http://example.com/default"));

        // Un-namespaced element (prefix = None, namespace_uri = None).
        let plain_elem = doc.create_element_with_ns("plain", None, None)?;
        expect_eq!(doc.node_name(plain_elem)?, "plain");
        expect_eq!(doc.node_prefix(plain_elem)?, None);
        expect_eq!(doc.node_namespace(plain_elem)?, None);

        // Invalid combinations return InvalidOperation.
        expect_true!(doc.create_element_with_ns("bad", Some("w"), None).is_err());
        expect_true!(doc
            .create_element_with_ns("bad", Some(""), Some("http://example.com/ns"))
            .is_err());
        expect_true!(doc.create_element_with_ns("bad", Some("w"), Some("")).is_err());
        expect_true!(doc.create_element_with_ns("bad", None, Some("")).is_err());

        Ok(())
    }
}
