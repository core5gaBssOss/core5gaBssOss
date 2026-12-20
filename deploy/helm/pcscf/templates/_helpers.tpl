{{/*
The NF's config: the generated files/pcscf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "pcscf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/pcscf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
