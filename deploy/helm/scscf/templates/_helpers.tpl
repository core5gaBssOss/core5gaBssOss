{{/*
The NF's config: the generated files/scscf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "scscf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/scscf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
